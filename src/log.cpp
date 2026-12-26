// What the log says of dd2d9's own: the settings (LogInit), names of interfaces. (The log itself:
// shared/logfile.cpp and crashlog.cpp.)
#include "common.h"

#include <cstdio>

namespace dd2d9 {

void LogInit() {
    if (!OpenLog(g_config.log, g_config.logFile, "dd2d9 " DD2D9_VERSION)) return;
    static const char* kDisplay[] = {"switch", "window", "borderless"};
    static const char* kStretch[] = {"aspect", "fill", "integer"};
    static const char* kAutoOnOff[] = {"auto", "on", "off"};  // (minimize=, vsync=, d3d=, flipcopy=)
    static const char* kFilter[] = {"point", "linear", "sharp"};
    Log(1, "settings: display=%s minimize=%s stretch=%s filter=%s vsync=%s d3d=%s d3d9=%s d3d9ex=%s dpiaware=%s mousemerge=%s log=%d",
        kDisplay[g_config.display], kAutoOnOff[g_config.minimize], kStretch[g_config.stretch], kFilter[g_config.filter],
        kAutoOnOff[g_config.vsync], kAutoOnOff[g_config.d3d], g_config.systemD3D9 ? "system" : "game",
        g_config.d3d9Ex ? "on" : "off",
        g_config.dpiAware ? "on" : "off", g_config.mouseMerge ? "on" : "off", g_config.log);
    if (g_config.minimize == kMinimizeAuto && g_tilingWm)
        Log(1, "minimize=auto: the fullscreen window isn't minimized under %s, which doesn't minimize windows",
            g_tilingWm);
    Log(1, "settings: fpslimit=%d ram=%d vram=%d cpu=%d cpus=%d desktopbpp=%d lockwhole=%s zaccess=%s mipmaps=%s anisotropy=%d alternatepixelcenter=%s render32=%s depth24=%s antialiasing=%d antialias2d=%s texfilter=%s wbuffer=%s overlaybias=%d videooverlay=%s palettizedtextures=%s heapzero=%s fairlocks=%s safetimers=%s joypoll=%s selfsuspend=%s nobuffering=%s safeterminate=%s flipcopy=%s gdifullscreen=%s", g_config.fpsLimit, g_config.ramMB,
        g_config.vramMB, g_config.cpuMHz, g_config.cpus, g_config.desktopBpp, g_config.lockWhole ? "on" : "off", g_config.zAccess ? "on" : "off", g_config.mipmaps ? "on" : "off", g_config.anisotropy, g_config.pixelCenter ? "on" : "off",
        g_config.render32 ? "on" : "off", g_config.depth24 ? "on" : "off", g_config.msaa, g_config.aa2d ? "on" : "off",
        g_config.texLinear ? "linear" : "game", g_config.wbuffer == 2 ? "force" : g_config.wbuffer ? "on" : "off",
        g_config.overlayBias, g_config.overlays ? "on" : "off", g_config.palTextures ? "on" : "off",
        g_config.heapZero ? "on" : "off", g_config.fairLocks ? "on" : "off", g_config.safeTimers ? "on" : "off", g_config.joyPoll ? "on" : "off", g_config.selfSuspend ? "on" : "off", g_config.noBuffering ? "on" : "off", g_config.safeTerminate ? "on" : "off",
        kAutoOnOff[g_config.flipCopy], kAutoOnOff[g_config.gdiFullscreen]);
    const auto oo = [](bool b) { return b ? "on" : "off"; };
    Log(1, "settings: gpumesh=%s gpuexec=%s gpulights=%s gputl=%s gpureadback=%s gpups=%s gpu2d=%s", oo(g_config.gpuMesh),
        oo(g_config.gpuExec), oo(g_config.gpuLights), oo(g_config.gpuTl), oo(g_config.gpuReadback), oo(g_config.gpuPs),
        oo(g_config.gpu2d));
    {
        std::string modes = g_config.modes == 0 ? "all" : g_config.modes == 1 ? "classic" : "";
        for (int i = 0; g_config.modes == 2 && i < g_config.modeCount; i++)
            modes += (i ? "," : "") + std::to_string(g_config.modeList[i][0]) + "x" + std::to_string(g_config.modeList[i][1]);
        static const char* const kInput[] = {"off", "all", "controllers", "keyboardmouse"};
        const std::string aspect =
            g_config.aspectW ? std::to_string(g_config.aspectW) + ":" + std::to_string(g_config.aspectH) : "game";
        const std::string res = g_config.scale > 0 ? (g_config.scale == 1 ? "game" : std::to_string(g_config.scale) + "x")
                                : g_config.scaleW ? std::to_string(g_config.scaleW) + "x" + std::to_string(g_config.scaleH)
                                                  : "desktop";
        Log(1, "settings: modes=%s inputdevices=%s aspect=%s resolution=%s", modes.c_str(), kInput[g_config.inputDevices + 1],
            aspect.c_str(), res.c_str());
    }
    if (g_config.drawTrace) Log(1, "settings: drawtrace=on (a frame's Direct3D draws logged every 600 scenes: a large log)");
    if (LoadedBehindWrapper()) Log(1, "loaded behind a wrapper (as %s)", Utf8(BaseName(g_dllPath)).c_str());
    CrashLoggerInstall();
}

void NoteInterface(bool direct3d, int directx, const char* name) {
    static volatile LONG newest[2];
    volatile LONG* at = &newest[direct3d ? 1 : 0];
    for (LONG seen = *at;;) {
        if (directx <= seen) return;
        const LONG was = InterlockedCompareExchange(at, directx, seen);
        if (was == seen) break;
        seen = was;
    }
    if (LogLevel() < 1) return;
    Log(1, "%s is running %s %d (%s)", Utf8(BaseName(ModulePath(nullptr))).c_str(), direct3d ? "Direct3D" : "DirectDraw", directx, name);
}

const char* GuidName(REFIID r) {
    struct Entry { const GUID* g; const char* n; };
    static const Entry kNames[] = {
        {&IID_IUnknown, "IUnknown"},
        {&IID_IDirectDraw, "IDirectDraw"}, {&IID_IDirectDraw2, "IDirectDraw2"},
        {&IID_IDirectDraw4, "IDirectDraw4"}, {&IID_IDirectDraw7, "IDirectDraw7"},
        {&IID_IDirectDrawSurface, "IDirectDrawSurface"}, {&IID_IDirectDrawSurface2, "IDirectDrawSurface2"},
        {&IID_IDirectDrawSurface3, "IDirectDrawSurface3"}, {&IID_IDirectDrawSurface4, "IDirectDrawSurface4"},
        {&IID_IDirectDrawSurface7, "IDirectDrawSurface7"}, {&IID_IDirectDrawPalette, "IDirectDrawPalette"},
        {&IID_IDirectDrawClipper, "IDirectDrawClipper"}, {&IID_IDirectDrawColorControl, "IDirectDrawColorControl"},
        {&IID_IDirectDrawGammaControl, "IDirectDrawGammaControl"},
    };
    for (const auto& e : kNames)
        if (IsEqualGUID(r, *e.g)) return e.n;
    static thread_local char buf[40];
    snprintf(buf, sizeof(buf), "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", r.Data1, r.Data2, r.Data3,
             r.Data4[0], r.Data4[1], r.Data4[2], r.Data4[3], r.Data4[4], r.Data4[5], r.Data4[6], r.Data4[7]);
    return buf;
}

}  // namespace dd2d9
