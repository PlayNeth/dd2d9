# dd2d9

A drop-in `ddraw.dll` that runs **DirectDraw and Direct3D 3–7 games** on Direct3D 9, on modern Windows and on Linux.

dd2d9 is a reimplementation of Windows XP SP3's `ddraw.dll`: DirectDraw 1–7 and Direct3D 3–7, drawn through Direct3D 9. It aims to behave call for call like the original (its checks, return codes and their order follow XP's own code), with XP's bugs fixed and modern options added: scaling filters, antialiasing, anisotropic filtering, a frame limiter, and the answers old games expect about memory, the processor and the desktop's colour depth. It's a single file, `ddraw.dll`, with no runtime to install.

---

## Contents

- [Requirements](#requirements)
- [Installing](#installing)
- [Uninstalling](#uninstalling)
- [What it does](#what-it-does)
- [Settings](#settings)
- [Files dd2d9 uses](#files-dd2d9-uses)
- [Troubleshooting](#troubleshooting)
- [Building from source](#building-from-source)
- [For developers](#for-developers)
- [How dd2d9 is made](#how-dd2d9-is-made)
- [License](#license)

---

## Requirements

- A **32-bit game** that uses DirectDraw (DirectX 1–7), with or without Direct3D 3–7.
- **Windows Vista or later** with Direct3D 9, or **Linux** with Wine or Proton. (Not Windows XP: dd2d9 uses Vista's locks and timers.) Under Wine, dd2d9 presents through the prefix's Direct3D 9: Wine's own (wined3d), or DXVK if it's installed in the prefix.
- **For games that also use 3dfx Glide** (Need for Speed III, High Stakes, NFS4 and others of the Voodoo era): [gl2d9](https://github.com/PlayNeth/gl2d9) for the Glide part. Its README's [Using gl2d9 with dd2d9](https://github.com/PlayNeth/gl2d9#using-gl2d9-with-dd2d9) has the recommended settings for running both.

## Installing

### Windows

Copy `ddraw.dll` next to the game's exe. Don't replace the one in `System32` or `SysWOW64`.

### Linux (Wine / Proton)

Either unzip the release and run `install.sh` for the prefix the game uses:

```sh
WINEPREFIX=~/Games/foo ./install.sh                  # every program in the prefix
WINEPREFIX=~/Games/foo ./install.sh --app game.exe   # only game.exe; the rest keep Wine's ddraw
```

That copies the `ddraw.dll` beside the script (or `build/ddraw.dll`, in a source tree) into the prefix's 32-bit system folder (`syswow64` in a 64-bit prefix, `system32` in a 32-bit one), keeping Wine's own beside it as `ddraw.dll.wine`, sets the `ddraw=native,builtin` override (for the prefix, or with `--app` for the named programs only), and creates `C:\windows\dd2d9.ini` from `dd2d9.ini.example` if there's none. After a Wine or Proton update, run it again: the update may put Wine's `ddraw.dll` back, and where it doesn't, the copy kept of Wine's own is the old Wine's until you do.

Or, for one game: put `ddraw.dll` next to the game's exe and run the game with `WINEDLLOVERRIDES="ddraw=n"`.

### Games that draw with GDI (no DirectDraw)

Some games of the era draw with plain GDI and go fullscreen by switching the display with `ChangeDisplaySettings` (Pajama Sam 2 and the other Humongous games). They load no `ddraw.dll`, so dd2d9 comes in with its loader: put `winmm.dll` from the release next to the game's exe, with `ddraw.dll` beside it (or, under Wine, installed in the prefix). It passes every call on to Windows' own `winmm.dll` and loads dd2d9, which then shows the game's display mode itself, scaled as for a DirectDraw game (`gdifullscreen`). Under Wine, add the override for it: `WINEDLLOVERRIDES="ddraw,winmm=n,b"`.

Another `winmm.dll` wrapper in the same folder: rename it `winmm_next.dll`, and dd2d9's passes the calls on to it instead (if it works under another name). One that has to keep its name can load dd2d9 itself: `LoadLibrary` the `ddraw.dll` beside it and call its `WinmmProxyAttach` (or `DD2D9_GdiFullscreen`) export, no arguments, before the game's code runs. reAL's `winmm.dll` does: with reAL, put only dd2d9's `ddraw.dll` beside it. A game that turns out to draw with DirectDraw, OpenGL, Glide or Direct3D 8 is left to them.

### Checking it works

Set `log=1` in `dd2d9.ini` and start the game. `dd2d9.log` appears next to the game's exe, with the version, the config files read and the settings in effect.

## Uninstalling

- **Windows:** delete `ddraw.dll` from the game's folder.
- **Wine / Proton:** `WINEPREFIX=~/Games/foo ./install.sh --uninstall` puts Wine's `ddraw.dll` back and removes the prefix's override. It keeps `dd2d9.ini`; overrides made with `--app` stay, but fall back to Wine's `ddraw`.
- You can also delete `dd2d9.ini` and `dd2d9.log`.

---

## What it does

### DirectDraw

- **Every interface version:** IDirectDraw 1, 2, 4 and 7, IDirectDrawSurface 1, 2, 3, 4 and 7, palettes, clippers, gamma and colour controls, and the video port container. Their method tables are writable, as `ddraw.dll`'s, for overlays and patches that hook them.
- **Calls behave as in XP's `ddraw.dll`:** the checks, their order and the return codes follow its decompiled code, from `Blt`'s rectangle and flag rules to attachments, palettes and clippers.
- **Surfaces in system memory,** laid out as `ddraw.dll` lays them out. `Lock` gives a direct pointer, and `GetDC` puts a GDI device context right on that memory, so games that draw text with GDI work; a `DDSCAPS_OWNDC` surface keeps its DC, as on XP.
- **A software blitter for all 2D:** colour fills, raster ops, stretching, mirroring, source and destination colour keys (ranges too, compared colour by colour, as XP's driver compared them in video memory), overlapping copies, and conversion between 8, 16, 24 and 32-bit formats (to 8 bits, the nearest palette entry). Colour-keyed copies (sprites) use SSE2.
- **Flip chains** swap memory between surfaces, as the hardware did, including chains games put together themselves.
- **Presenting:** a thread of its own owns the Direct3D 9 device. It converts only the changed part of the image (applying the palette and the gamma ramp), scales it into the game's window and presents it, without holding up the game. Frames go out through the device's own `Present`, so overlay and capture tools (RivaTuner, Afterburner) show and record them, 2D games included; through a swap chain of its own (`IDirect3DSwapChain9::Present`) only for a window larger than the device's image, and under Wine or without the desktop compositor for a Direct3D game flipping without vsync.
- **Gamma and colour controls:** the primary's gamma ramp, calibrated by a gamma calibrator registered as for `ddraw.dll` (`DDSGR_CALIBRATE`), and `IDirectDrawColorControl`'s brightness, contrast, hue and saturation on the primary and on overlays, as the DirectX 7 SDK has them, applied to the picture (by pixel shaders, or by the CPU where there are none).
- **V-sync as the game asks:** `Flip` waits for its frame unless the game passes `DDFLIP_NOVSYNC`; a Direct3D game that keeps flipping without vsync is also presented without waiting, so its frames aren't held to the refresh rate. `WaitForVerticalBlank`, `GetScanLine` and `GetVerticalBlankStatus` follow the desktop compositor's vblank wherever there is one (`vsync=off` too), and a virtual vblank timer elsewhere (Wine, no compositor).

### Display modes and windows

- **Real display mode switches** for exclusive-mode games, as the original did. The colour depth stays virtual: an 8-bit game runs on a 32-bit desktop. If the monitor lacks the mode, dd2d9 falls back to a borderless window with the image scaled. `display=window` and `display=borderless` avoid mode switches altogether.
- **Alt+Tab as in `ddraw.dll`:** losing focus restores the desktop and minimizes the game (not under i3 and sway, which don't minimize windows: `minimize=`), and coming back sets it up again. The game is told of it as `ddraw.dll` tells it (not while its window is minimized: one left minimized in front, as Wine does under window managers that don't minimize, is restored a moment later; Alt+Tab's Tab let go sets it aside at once), and while it is in front the system's error boxes, the cursor shadow, hot tracking and the IME status window are off. A window that would be minimized with no taskbar button (owned, a tool window, or one the taskbar missed) stays reachable: its owner is minimized instead, or it gets a button while in the background. The screensaver and monitor power-off are blocked while the game is in front.
- **Lost surfaces as in `ddraw.dll`:** mode changes and focus loss make surfaces lost until the game restores them, as games expect; a mode change loses every DirectDraw object's surfaces, as on XP, not only those of the object that made it. Unlike on real hardware, their contents survive.
- **Several DirectDraw objects:** a second one taking exclusive mode takes it over from the first, for games that recreate their DirectDraw object without releasing the old one. In normal mode, a window shows the object that last drew into it (a video renderer's movie over the game, as with DirectShow's Video Mixing Renderer 7).
- **The game sees its own display mode as the screen** when it's shown scaled or in a window, as after a real mode switch. Its cursor functions, every way of asking for the screen's size (`GetSystemMetrics`, the desktop window's rectangle, `GetMonitorInfo`, `EnumDisplaySettings`' current mode), its window's rectangles and coordinate conversions, and its window's mouse messages are translated, so it sees its mode's coordinates with its window as the screen, and the cursor never leaves that screen. A `ChangeDisplaySettings` to that mode does nothing. The window's size messages and GDI's screen size are the mode's too. Graphics and input DLLs in the game folder (DXVK...) keep the real values.
- **Movies played by Windows' video player (MCI) into the game's window** are scaled and placed with the game's image: the position the game gives in its mode's coordinates is translated, as the mouse's is, and so are the player's window control (MCIWnd), the picture placed in it and the command interface (`mciSendCommand`, the player's own child window included, also opened by command string and moved by the game). The area a game is asked to repaint (`WM_PAINT`) is in its mode's coordinates too.
- **Fullscreen goes to the primary monitor,** as with `ddraw.dll`: `display=switch` and `display=borderless` alike, wherever Windows put the game's window. `display=window` stays where the window is.
- **Windowed games** get a desktop-sized primary surface, and the part under their window is shown, in whichever of the program's own windows it draws into (since 2.5.0; not on the desktop or over other programs, as `ddraw.dll` could); what a game draws into that window itself with GDI blits (`StretchDIBits`, `BitBlt` and the like) goes into the primary, so it shows with dd2d9's frames instead of flickering with them.
- **Overlays:** overlay surfaces (RGB, YUY2, UYVY or YV12) are laid over the primary as it's presented, as the hardware showed them without touching its pixels: stretched or shrunk, mirrored, behind a destination colour key, with a source key (ranges too), bobbing a field at a time (`DDOVER_BOB`, `DDFLIP_ODD`, `DDFLIP_EVEN`), with alpha and colour controls as the DirectX 7 SDK has them (the overlay's own alpha, alpha surfaces for it and for the destination, constants, edge blending around its source key), in their z-order. `UpdateOverlay`, the position and z-order methods and overlay flip chains follow `ddraw.dll`'s checks. A windowed program paints the destination key into its window with GDI, so dd2d9 also looks for the key in what that window draws; in a window, only the part of an overlay over the program's own window shows. The video port container answers as with the Voodoo3: one port, which can't be made. `videooverlay=off` reports no overlay hardware.
- **`DDSCL_CREATEDEVICEWINDOW`**'s `DirectDrawDeviceWnd` window covers the screen in exclusive mode and shows the picture, its mouse messages its own, as `ddraw.dll`'s.
- **PrintScreen** copies the primary to the clipboard in exclusive mode where `EnablePrintScreen` is set under `HKLM\Software\Microsoft\DirectDraw`, as `ddraw.dll` does.
- **An 8-bit mode's screen is a palette device to GDI,** as on XP: `GetDeviceCaps` says so, and `GetSystemPaletteEntries` and `GetSystemPaletteUse` give the primary's palette as XP's GDI had it (the static colours at its ends while the primary has none).

### Direct3D

- **Direct3D 7** (`IDirect3D7`, `IDirect3DDevice7`, vertex buffers), matched to XP's `d3dim700.dll`, drawn through the same Direct3D 9 device dd2d9 presents with. It works on Windows' Direct3D 9 and on DXVK alike.
- **Direct3D 3–6** (devices, viewports, lights, materials, textures, execute buffers and vertex buffers), matched to XP's `d3dim.dll`. As on XP, every vertex goes through a CPU front end (transformed, lit with the DirectX 5 or 6 light model, fogged and clipped), then Direct3D 9 draws it. The old render states are mapped onto texture stages as Microsoft's own rasterizer mapped them.
- **2D over 3D works:** textures, render targets and Z buffers get a GPU copy, and what Direct3D drew is read back before DirectDraw touches the pixels, so HUDs and menus drawn over a 3D frame show.
- **Z buffers can be locked and blitted** by DirectDraw like any surface, where the GPU samples depth textures (`INTZ`: nearly all do, DXVK too; for Z buffers without stencil also AMD's `DF24` and `DF16`) and `zaccess` isn't `off`. Each lock waits for the GPU and copies the buffer back; a lock of at most 64×64 pixels (a lens flare's occlusion test) copies only its rectangle. With antialiasing on, a multisampled Z buffer is resolved for it (`RESZ`); a GPU without that turns antialiasing off the first time DirectDraw reads or writes a Z buffer.
- **Cube maps** become Direct3D 9 cube textures, their faces drawn into read back as other render targets are.
- **Bump maps** (`DDPF_BUMPDUDV`: U8V8, U5V5L6, U8V8L8) are listed and drawn where the GPU has environment-mapped bump mapping.
- **Luminance and alpha-only textures** (8-bit luminance, luminance with alpha, 8-bit alpha) are drawn as Direct3D 9's own formats; Direct3D 7 hardware devices list them.
- **Any number of lights** on a Direct3D 7 device: with more enabled than the GPU lights at once (8 as a rule), dd2d9 lights those draws itself, as XP lit a hardware device's vertices, and Direct3D 9 draws them.
- **Textures Direct3D drew into** are copied on the GPU when used, mipmapped, colour-keyed (the key made transparent by a pixel shader) and palettized ones too (each colour made the palette entry the CPU's copy would give it).
- **Clip status and picking:** Direct3D 7's `GetClipStatus` follows what's drawn (the clip codes of untransformed vertices, with vertex blending and the user clip planes, and their extents with `D3DRENDERSTATE_EXTENTS`). Direct3D 3–6's `Pick` finds the triangles under the point with their depth (the visible part of one the clip volume cuts), `D3DOP_SPAN` is drawn (as points, as XP's driver path did), and Ramp devices light in shades of the material's colour, as the monochromatic Ramp model did.
- **What Direct3D 9 lacks is emulated:** palettized textures (8-bit, and the 1-, 2- and 4-bit ones a game may create), and the software devices rendering to 8-bit surfaces as XP's RGB and Ramp rasterizers did (an 8-bit primary drawn into shown through its palette on the GPU).
- **The gamma ramp** applies to 3D frames too.

### Options beyond the original

- **Scaling:** keep the aspect ratio, fill the screen or scale by whole numbers, with sharp-bilinear (the default), point or linear filtering.
- **3D quality:** antialiasing, anisotropic filtering, mipmaps for textures that have none, linear filtering of point-filtered textures, 32-bit rendering of 16-bit targets (no banding) and 24-bit Z buffers.
- **Old-hardware fixes:** emulated W buffering (no z-fighting of light maps on roads in NFS III), and light maps and decals pulled forward as 16-bit depth buffers rounded them.
- **A frame limiter** for games that run too fast or use a whole processor core.
- **GDI games fullscreen:** a game that draws with GDI and asks Windows for 640x480 (`ChangeDisplaySettings`), loaded through dd2d9's `winmm.dll`, gets that mode from dd2d9: the game sees a 640x480 screen and its drawing (WinG's included) is shown scaled, where the screen or Wine refused the mode and the game stayed a 640x480 window in the middle of the desktop (`gdifullscreen`).
- **Sharp on scaled displays:** the game is told the real screen and shown 1:1 at 125%, 150% and other display scalings, its window in `display=window` enlarged to match (`dpiaware`), where Windows would stretch the picture of a program of the era and blur it.
- **High-polling-rate mice:** a DirectInput mouse's buffered moves come merged (`mousemerge`), one entry per axis between two button changes, so a game reading a few each frame keeps up with a 1000–8000 Hz mouse instead of stuttering or losing moves.
- **What the game is told about the machine,** as a PC of its era would answer:
  - 1 GB of memory by default (`ram`): Windows reports 2 GB and a 4 GB page file, and old games overflow adding them up and claim there isn't enough;
  - one processor for its threads (`cpus`), and a 2 GHz clock in the registry (`cpu`);
  - a 256-colour, 16 or 24-bit desktop (`desktopbpp`) for games that refuse a 32-bit one, through DirectDraw, GDI and the display settings alike.
- **Windows 9x and XP behaviour games relied on,** on by default:
  - memory from the process heap comes zeroed (`heapzero`), for games that read it before writing, such as Daytona USA Deluxe;
  - a critical section a thread releases goes to the thread waiting for it (`fairlocks`), where Windows since Vista lets the releasing thread take it straight back (KOF 99 Evolution's intro movie);
  - a multimedia timer's callback gets back the registers it should have kept (`safetimers`), as Windows up to XP gave them back; Windows 10 and 11 crash after a callback that doesn't keep them (Mega Man X's sound library). Sound callbacks (`waveOutOpen`, `midiOutOpen`) get them back too, with `selfsuspend=off`;
  - the game's joystick reads are answered from a thread of dd2d9's (`joypoll`), so a sound library that suspends the game's main thread, as Miles Sound System 3 does, can't leave it holding a joystick lock its own handler then waits for;
  - a sound callback that suspends its own thread carries on (`selfsuspend=off`): Miles Sound System 3's sound callback suspends the main thread, and since Vista it runs on that very thread (Mega Man X stood still on a black screen). Anywhere else, a thread suspending itself is suspended;
  - a file the game opens with `FILE_FLAG_NO_BUFFERING` is opened without it (`nobuffering=off`), as Windows 95 and 98 ignored the flag; since NT every read of such a file must be whole, aligned sectors, and Biko crashed reading a 60-byte header that way;
  - a thread the game terminates isn't killed while it holds the loader's lock (`safeterminate`): it gets 20 ms to end by itself and is then terminated with that lock held by the caller. Need for Speed III ends its movies by terminating the stream thread the moment the thread says it is done; on more than one processor that catches the thread in the middle of its ending, with the lock no thread can start without, and the game froze on a black screen;
  - while Direct3D Retained Mode (`d3drm.dll`) is loaded, the back buffer gets a copy of the frame just shown after each `Flip` (`flipcopy=auto`), where a flip leaves it the frame before: Retained Mode clears and draws again only the squares that changed, and the rest of its next frame showed the older one (Biko: a mosaic of two frames).

### Differences from `ddraw.dll` on purpose

- **Fullscreen windows:** dd2d9 keeps the window's style, as `ddraw.dll` does, but presents into the client area, so it makes the window slightly larger than the screen with its frame just off it.
- **8-bit to RGB blits use the palette** (`ddraw.dll` copies the index as grey).
- **`display=window` doesn't lose surfaces on focus loss:** the game keeps running.
- **`display=borderless` (and `window`) don't lose surfaces across Alt+Tab:** they report lost in the background, but back in front nothing is lost, as the display never left the game's mode (`display=switch` still loses them, as `ddraw.dll` did). Need for Speed: High Stakes never restores its flip chain and quit at the first failed Flip.
- **Surface memory has slack around it:** games that clip sprites loosely write a few rows past the bottom or above the top of their buffers, which XP's video memory and heap took without a crash.
- **Back from Alt+Tab, surfaces outside the primary's flip chain can still be drawn with.** They report lost as in `ddraw.dll`, but keep their pixels, so games that don't restore all of theirs keep working (Captain Claw). In the background, lost surfaces can still be locked, for the same game.
- **Surfaces of a complex surface that outlive it stay usable** (Jazz Jackrabbit 2 keeps drawing to its old back buffer).
- **No reference leak** when a DirectDraw 1 flip chain shrinks (`ddraw.dll` leaks one).
- **A second DirectDraw object takes exclusive mode over** from a first one that has lost activation, or whose window is gone or hidden.
- **Each DirectDraw object in normal mode keeps its own display mode.** In `ddraw.dll` the display mode is one for all: a mode one object sets shows in the others' `GetDisplayMode` and makes their `TestCooperativeLevel` return `DDERR_WRONGMODE`. In dd2d9 only an exclusive object's mode is shown to the others.
- **Alt+Tab's and Alt+Esc's key-up and a suspend request set the game aside only where a focus loss minimizes its window:** left as it is (`minimize=off`, i3 and sway, `DDSCL_NOWINDOWCHANGES`), it would stay set aside in front, with nothing to restore it from.
- **A DirectInput mouse's buffered moves come merged** (`mousemerge=on`): `dinput.dll` and `dinput8.dll` give one entry per move the mouse reported, a thousand or more a second today.
- **The process handles the display's scaling itself** (`dpiaware=on`): `ddraw.dll` left that to Windows, which on a scaled display tells the game a smaller screen and stretches its picture.
- **Direct3D 3–6 checks what `d3dim.dll` used blindly:** unknown handles, a draw with no viewport, bad vertex types, execute-buffer offsets past the buffer and NULL pointers give errors instead of crashes.

### The same as in XP

These look like gaps, and are how XP's `ddraw.dll` behaves:

- **`BltBatch`** checks its arguments and fails with `DDERR_UNSUPPORTED`.
- **FourCC surfaces** are DXT1–5, YUY2, UYVY and YV12, what `GetFourCCCodes` lists, made where XP made them (measured with a Voodoo3's driver). They blit to and from any surface through a decoding to 32-bit colour, encoded again when written (YUV as BT.601 video levels); their colour keys are compared as the colour they decode to.
- **Overlays** take no alpha from their destination's own (`DDOVER_ALPHADEST`): the primary has no alpha in its format, and `CreateSurface` refuses the `DDSCAPS_ALPHA` surface that would give it one. An alpha surface named in `UpdateOverlay` works.
- **Video ports** can't be made: there is nothing to capture from, and the Voodoo3's driver refused one too.

### Known limit

- **Direct3D's Z buffer on GPUs without depth textures** (for a Z buffer with stencil: no `INTZ`), or with `zaccess=off`: DirectDraw doesn't see what Direct3D drew into it. It can clear one (`DDBLT_DEPTHFILL`), and a lock shows Direct3D's clears, not its triangles.

---

## Settings

dd2d9 reads these files in order, later ones winning:

1. `C:\windows\dd2d9.ini` (in a Wine prefix, `drive_c/windows/dd2d9.ini`; `install.sh` creates it);
2. `dd2d9.ini` next to `ddraw.dll`;
3. `dd2d9.ini` next to the game's exe;
4. the file named by the `DD2D9_INI` environment variable.

Keys outside any section, in `[dd2d9]` or in `[default]` apply to every game. A `[game.exe]` section applies to that exe only. [`dd2d9.ini.example`](dd2d9.ini.example) explains every key.

| Setting | Values (default first) |
| --- | --- |
| `display` | `switch` (real mode switches), `window`, `borderless` |
| `minimize` | `auto` (a fullscreen game's window is minimized when the game loses the focus, as with `ddraw.dll`, except under i3 and sway), `on`, `off` (left as it is). Tiling window managers don't minimize windows: under Wine a game's window minimized there didn't get the keyboard focus back from another workspace, and the game's mouse stood still. `auto` finds i3 and sway by the `I3SOCK` and `SWAYSOCK` they give the programs they start, or by the session's desktop (`XDG_CURRENT_DESKTOP`, `XDG_SESSION_DESKTOP`, `DESKTOP_SESSION`), or under Wine by their IPC socket, and stops minimizing once a window manager leaves the window minimized in front; under another tiling window manager, set `off`, but not under one that minimizes: under Openbox the window, left as it is, came back in front as soon as another desktop was switched to |
| `dpiaware` | `on`: the process handles the display's scaling (per monitor where Windows has it): the game sees the real screen, its picture is shown 1:1, and in `display=window` its window is enlarged by the scaling as far as the screen takes it; `off`: Windows scales the game, blurred. Left as it is when the game's manifest or compatibility settings set it |
| `stretch` | `aspect`, `fill`, `integer` |
| `aspect` | `game` (square pixels); a shape such as `4:3`: an exclusive-mode game's screen shown in that shape whatever its mode's size, as a CRT showed 320x200 or 1280x1024. A mode of another shape isn't switched to then but scaled in a borderless window; `stretch=fill` still fills the screen |
| `resolution` | `game`; `2x` to `8x`, `desktop` or a size such as `1920x1080` (the fewest whole times that reach it): Direct3D 3–7 drawn at that many times the game's own pixels. The game sees its own resolution everywhere: its 2D, text and what it writes or reads through `Lock` and `GetDC` are put into the larger picture or averaged out of it. Its modes aren't switched to then unless they are the desktop's size (a borderless window has the pixels to show it). 8-bit targets stay at the game's size. Works with `antialiasing`. `scale` is the same setting |
| `filter` | `sharp` (sharp bilinear: flat pixels, blended only over one screen pixel at their edges), `point`, `linear` |
| `vsync` | `auto` (the game decides), `on`, `off` (never waits, at most two presents a refresh). Under Windows' desktop compositor dd2d9 paces the frames to the screen's refresh itself; elsewhere (Wine, no compositor) Direct3D 9's vsync does |
| `d3d` | `auto`: dd2d9's own Direct3D 3–7; `off`: no Direct3D (2D only) |
| `d3d9` | `system` (Windows' or the prefix's `d3d9.dll`, even when the game folder has DXVK's), `game` (the one the game loads) |
| `d3d9ex` | `on`: a Direct3D 9Ex device (Windows Vista and later, Wine, DXVK), which Windows doesn't take away at Alt+Tab or a mode change, so there is nothing to reset and upload again when the game comes back; a Direct3D 9 one where there is no 9Ex. `off`: Direct3D 9, as before 2.4.0. The game sees no difference: its surfaces are lost and restored as before |
| `fpslimit` | `0` (off); frames per second at most |
| `gdifullscreen` | `auto`: on when dd2d9 was loaded by its `winmm.dll` or another wrapper that asks for it (a game that loads no `ddraw.dll`); `on`; `off`. A game with no DirectDraw object of its own that switches the display with `ChangeDisplaySettings` gets a display mode of dd2d9's own (always 32-bit), in exclusive mode on its window, and its GDI blits to that window are drawn into it; a switch back to the desktop's mode, or to none, ends it. Not `off` also covers a DirectDraw game in exclusive mode that sets a mode (16 bits or more) and draws with GDI blits to its window without making a primary: those go into a primary of dd2d9's own, shown scaled as the game's would be |
| `mousemerge` | `on`: a DirectInput mouse's buffered moves (`GetDeviceData`; DirectInput 1–8) merged, one entry per axis between two button changes, its buffer made 128 entries or more (a 1000–8000 Hz mouse made Need for Speed III stutter); `off`: as DirectInput gives them |
| `antialiasing` | `0` (off); `2`, `4` or `8` samples |
| `antialias2d` | `off`: with `antialiasing`, 2D drawn through Direct3D (HUDs, menus: screen-aligned, the depth test off or always passing, no depth written) stays pixel-sharp; `on`: antialiased like the 3D |
| `anisotropy` | `0` (off); `2`, `4`, `8` or `16`, on textures the game filters smoothly |
| `mipmaps` | `off`; `on`: the GPU makes smaller levels for textures the game gave none |
| `texfilter` | `game`; `linear`: point-filtered textures drawn bilinear (cut-outs keep the game's filtering) |
| `render32` | `off`; `on`: 16-bit render targets drawn in 32 bits (no banding in blending and fog) |
| `depth24` | `off`; `on`: 16-bit Z buffers made 24-bit (less z-fighting in the distance) |
| `wbuffer` | `on`: W buffering offered and emulated; `force`: also for transformed vertices; `off` |
| `overlaybias` | `on`: light maps and decals pulled forward one 16-bit depth step; `off`; a number for more steps |
| `gpumesh` | `on`: Direct3D 3–6 untransformed vertices transformed, lit and fogged by a vertex shader with XP's lighting models; `off`: on the CPU, as XP's front end did |
| `gpuexec` | `on`: execute buffers' vertices too (their positions and clip codes still on the CPU); `off`: on the CPU |
| `gpulights` | `on`: Direct3D 7 draws with more than 8 lights enabled lit by a vertex shader, with vertex blending, user clip planes and generated or transformed texture coordinates too; `off`: on the CPU |
| `gputl` | `on`: transformed vertices' fix-ups (emulated W depth, rhw, `alternatepixelcenter`) made by a vertex shader, which also draws those with table fog through a perspective projection (Wine's Direct3D 9 takes its depth from w there only); `off`: in a copy on the CPU |
| `gpureadback` | `on`: 16-bit render targets drawn in 32 bits converted on the GPU before they are read back; `off`: on the CPU |
| `gpups` | `on`: the texture stages (every Direct3D 7 op), the specular colour and table fog drawn by pixel shaders dd2d9 makes from the game's state. Table fog is worked out from each pixel's own depth (z, or w through a perspective projection), the same on Windows, Wine and DXVK; 8-bit textures of one level are sent as their indices and palette and looked up (filtered by the shader where the game asks for linear), so a palette change sends 1 KB instead of the whole texture converted. `off`: Direct3D 9's fixed pipeline, as 1.12 (on DXVK, table fog of transformed vertices then always comes from w, and with Intel's Windows driver always from z, so it can look wrong in games whose fog goes by the other). Draws whose vertex fog the fixed pipeline computes get no shader (wined3d draws that fog wrongly with one bound) |
| `gpu2d` | `on`: DirectDraw's Blts and colour fills drawn on the GPU where their target's pixels are there: a render target Direct3D drew into (sprites and HUDs over a 3D frame no longer read the frame back), and a flip chain's buffers in exclusive mode, which are kept and presented there. Copies, source colour keys and fills are drawn there (stretching and mirroring onto a Direct3D target too, each pixel the CPU blitter's choice); anything else, and a buffer the game keeps reading back (8 times), the CPU's way. `off`: on the CPU, as 1.13 |
| `alternatepixelcenter` | `off`; `on`: Direct3D drawn half a pixel up and left, as some old drivers offered |
| `ram` | `1024`: MB of memory games are told about, at most `2047`; `0`: the real values |
| `vram` | `512`: MB of video memory DirectDraw reports, `1`–`2047` |
| `cpu` | `2000`: MHz in the registry; `0`: the real clock |
| `cpus` | `1`: processors the game's threads run on and the game is told about, numbered from 0 (`GetSystemInfo` and the affinity calls). The sound mixer's, Direct3D 9's, the display driver's and dd2d9's own threads are left on any processor, as the sound and the card were outside the game's processor on a machine of the time; `0`: all, for everything |
| `heapzero` | `on`: the game's heap memory comes zeroed, as fresh memory often was on Windows 9x (Daytona USA Deluxe needs it); `off`: as Windows gives it |
| `fairlocks` | `on`: a critical section the game releases goes to the thread waiting for it, as up to Windows XP (KOF 99 Evolution's intro needs it); `off`: as Windows has it now |
| `safetimers` | `on`: a multimedia timer's callback (`timeSetEvent`) gets back the registers, stack and direction flag it should have kept, as up to Windows XP (Mega Man X needs it on Windows 10 and 11); `off`: as Windows has it now |
| `inputdevices` | DirectInput's list of devices as the game is given it (`EnumDevices`, DirectInput 1–8). `all`: every device, the list kept for 2 seconds and given again when the game asks again (Need for Speed: Porsche Unleashed asks over and over while it runs, and DirectInput looks at every device each time: a hitch each time; a controller plugged in shows up 2 seconds later at most); `controllers`: the same, with only keyboards, mice and game controllers listed (the other kinds, which a game can take for a joystick, hidden); `keyboardmouse`: no game controllers either; `off`: DirectInput's own list, asked every time |
| `joypoll` | `on`: the game's joystick reads (`joyGetPosEx`, `joyGetPos`) are answered from what a thread of dd2d9's read a few milliseconds before (the first read of a joystick, and one after 2 s without any, goes to winmm when it isn't made inside a timer or sound callback); `off`: straight from winmm |
| `nobuffering` | `off`: `FILE_FLAG_NO_BUFFERING` is dropped from the game's `CreateFileA`/`CreateFileW`, as Windows 9x ignored it (Biko); `on`: kept, as Windows has it |
| `safeterminate` | `on`: `TerminateThread` waits up to 20 ms for the thread to end by itself and never kills it while it holds the loader's lock (Need for Speed III's movies on more than one processor); `off`: as Windows has it |
| `flipcopy` | `auto`: after each `Flip` the back buffer gets a copy of the frame just shown while Direct3D Retained Mode (`d3drm.dll`) is loaded (Biko needs it); `on`: always; `off`: never, as `ddraw.dll` has it |
| `selfsuspend` | `off`: a sound callback (`waveOutOpen`, `midiOutOpen`) that suspends its own thread carries on, and gets back the registers it should have kept (Mega Man X needs it since Vista); `on`: as Windows has it |
| `modes` | The display sizes `EnumDisplayModes` lists. `all`: the classic ones (320x200 to 1920x1080) that fit the screen and every size the monitor offers; `classic`: the classic ones alone; or the sizes themselves, as `640x480,800x600,1024x768` (at most 24, listed in that order, whatever the screen's size). For games that can't take a long list (a table of theirs overflows, a menu shows only the first few) or pick a size they can't draw at. Each is listed in 8, 16 and 32 bits; `SetDisplayMode` takes any size either way |
| `desktopbpp` | `32`; `8`, `16` or `24`: the desktop's colour depth the game is told about; while the game has a mode of its own, that mode's depth. With `8` a windowed game draws through a palette, as on a 256-colour desktop |
| `lockwhole` | `off`; `on`: a `Lock` of part of a surface counts as a change to all of it, for a game that writes outside what it locked |
| `zaccess` | `on`: Z buffers can be locked and blitted by DirectDraw where the GPU allows it; `off`: on the GPU only, for a driver that misbehaves with it |
| `palettizedtextures` | `on`: 8-bit palettized textures offered to Direct3D 3–7, as most cards of the time; `off`: not offered, as Matrox's G200/G400 (N.I.C.E. 2 then loads its 16-bit textures instead of its 256-colour ones) |
| `videooverlay` | `on`: overlay surfaces offered and laid over the primary when shown; `off`: no overlay hardware, so games blit instead |
| `log` | `0`; `1` (info); `2` (every blit, lock, flip, palette change, Direct3D 3 execute buffer, window message and failed call) |
| `drawtrace` | `off`; `on`: one frame's Direct3D draws logged every 600 scenes (about 10 s): their render states, depths and fog |
| `logfile` | a path; by default `dd2d9.log` next to the game's exe |

**Environment variables:** `DD2D9_INI` names an extra config file. `DD2D9_LOG=0`, `1` or `2` overrides `log`; any other value is taken as a log file path (for example `DD2D9_LOG='Z:\tmp\dd2d9.log'` under Wine).

## Files dd2d9 uses

| File | |
| --- | --- |
| `ddraw.dll` | dd2d9 itself. |
| `winmm.dll` | dd2d9's loader, only for games that draw with GDI and load no `ddraw.dll` (see [Games that draw with GDI](#games-that-draw-with-gdi-no-directdraw)). Every call goes on to Windows' `winmm.dll` (or `winmm_next.dll` beside it). |
| `dd2d9.ini` | Settings (see [Settings](#settings)). |
| `dd2d9.log` | Next to the game's exe, with `log=1` or more. If that folder can't be written to, the current folder or `%TEMP%`. A copy of the game started while another runs writes `dd2d9-<process id>.log` beside it (the newest few are kept). Send it with any bug report. |

## Troubleshooting

- **Nothing changes, and `log=1` writes no `dd2d9.log`:** dd2d9 isn't being loaded. Under Wine, check the `ddraw=n` override, or run `install.sh` again after a Wine update. On load, dd2d9 also sends a debug message saying where it was loaded from: under Wine 9, `WINEDEBUG=warn+seh` prints it; on Windows, use DebugView.
- **A game refuses to start on a 32-bit desktop** ("16 bit screen mode required"): set `desktopbpp=16` in a `[game.exe]` section; `desktopbpp=8` for one that asks for 256 colours.
- **A game says there isn't enough memory:** keep `ram` at its default, or lower it.
- **A game stutters or slows down while the mouse moves** (a 1000 Hz or faster mouse): keep `mousemerge=on`; a game that reads the mouse through window messages instead of DirectInput isn't covered.
- **The picture is blurred, or the game's screen too small, on a display scaled to 125% or more:** keep `dpiaware=on`; if the log says the awareness was set already, remove "Override high DPI scaling" from the game's compatibility settings, or set it to "Application".
- **A game runs too fast:** set `fpslimit`. If it times itself from the registry's processor clock, try `cpu=0`.
- **The mouse is off in a scaled or windowed mode:** please report it with `dd2d9.log` (`log=2`); the translation can't be turned off since 1.3.0.
- **Z-fighting (hatched light maps or decals):** try `wbuffer=force` or a higher `overlaybias`, and `depth24=on`.
- **A game that draws with GDI stays a small window in the middle of the screen** (it asks for 640x480 and doesn't get it): put dd2d9's `winmm.dll` next to it, see [Games that draw with GDI](#games-that-draw-with-gdi-no-directdraw).
- **A game crashes on an AMD card as it switches to fullscreen, or as it changes the display mode,** and `dd2d9.log` names AMD's hook DLL (`amdihk32.dll`): update the graphics driver. An older driver's hook crashed Mega Man X5 that way; a newer one doesn't.
- **Display mode switches are a problem:** `display=borderless` or `display=window` avoid them.
- **Under a tiling window manager, the game's mouse stops after switching workspaces:** set `minimize=off` (i3 and sway have it by default).
- **Under Wine with DXVK in the game's folder:** `d3d9=system`, the default, presents through the prefix's own Direct3D 9; `d3d9=game` uses the game folder's.
- **The mouse freezes, or a game's own cursor sticks in a corner, in a game that reads the mouse through DirectInput 1–7** (N.I.C.E. 2): DirectInput's older versions get the mouse through a low-level hook that today's Windows can drop, and some games then use whatever their failed read left behind. Put [dinputto8](https://github.com/elishacloud/dinputto8) (its `dinput.dll`) next to the game, which passes DirectInput 1–7 on to DirectInput 8.
- **A game shows nothing, or goes wrong on the way back from Alt+Tab, since 2.4.0:** try `d3d9ex=off`, and please report it with `dd2d9.log` if that helps.
- **Something else:** set `log=2` and look for failed calls in `dd2d9.log`. Please report problems with the log.

## Building from source

Requires Meson and an i686 mingw-w64 toolchain. Releases are built with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw)'s latest release, its `msvcrt` variant (the `ucrt` one needs the Universal C Runtime, which Windows Vista to 8.1 lack unless it's installed): put its `bin` folder on `PATH`. GCC's mingw-w64 builds it too (on Arch: `pacman -S mingw-w64-gcc meson`).

```sh
meson setup build --cross-file build-win32.txt
ninja -C build
```

The output is `build/ddraw.dll`, statically linked, with no MinGW runtime to install.

---

## For developers

### Repo layout

| Path | What |
| --- | --- |
| `src/` | The DLL. `ddraw.cpp` and the `dd*.cpp` files beside it (the DirectDraw object: display modes, focus, the window, timing, caps, surface creation, the video port container), `surface.cpp`, `attach.cpp`, `lock.cpp`, `buffer.cpp`, `palette.cpp`, `clipper.cpp` (surfaces, palettes, clippers), `blit*.cpp` and `fourcc.cpp` (the software blitter, DXT and YUV), `presenter.cpp`, `present*.cpp` and `quadpass.cpp` (presenting through Direct3D 9, the full-screen passes), `overlay.cpp`, `video.cpp`, `gpu.cpp` and `gpu*.cpp` (the shared Direct3D 9 device, GPU copies of surfaces and textures, drawing), `d3d7*.cpp` (Direct3D 7), `d3d6*.cpp` (Direct3D 3–6: objects, devices, viewports, the CPU vertex pipeline and execute buffers), `d3dxlate.cpp` (state translation both share), `compat*.cpp` and `hooks.cpp` (import patching for the compatibility options), `input*.cpp` (mouse translation), `convert.cpp` (SSE2 pixel conversion), `config.cpp`, `log.cpp`, `format.cpp`, `util.cpp` (config, logging, pixel formats, locks). |
| `shared/` | What dd2d9 and [gl2d9](https://github.com/PlayNeth/gl2d9) have in common: the settings files, the log and its crashes, `cpus`, `dpiaware`, the clock and `fpslimit`. The same in both repositories (see its README; `tools/check-shared.sh` compares them). |
| `tests/` | The test programs below. |
| `tests/wine/` | Runs Wine's own ddraw test suite against a build and compares it with a baseline (see its README). |
| `re/` | Reverse-engineering notes (below). |
| `tools/` | `runtests.sh`: runs the test programs under Wine and counts their results (below). `runprobe.sh`: runs fmtprobe with a build and compares what it wrote with an earlier run's. `ddtrace/`: a separate `ddraw.dll` that logs a game's DirectDraw and Direct3D calls in front of any `ddraw.dll` (Windows' own, dd2d9 or another wrapper), for comparing them call for call (see its README). |

### Tests

`build/ddtest.exe` (`tests/ddtest.cpp` and the `ddtest_*.cpp` files beside it) writes its results to `ddtest.txt`:
- with no argument, pixel-exact checks of blits, keys and their ranges, conversion, GDI (`DDSCAPS_OWNDC` too), YUV surfaces, interface versions, palettes, object lifetimes, cooperative levels and activation, gamma ramps (and the gamma calibrator, with `fmtcal.dll` beside it and the registry writable), the modules the hooks reach (with `hooktool.dll` beside it), and an 8-bit texture Direct3D draws into;
- `ddtest overlay` checks overlays (keys and their ranges, alpha, bob and field flips, colour controls on them and on the primary, the video port container) and `DDSCL_CREATEDEVICEWINDOW`'s window;
- `ddtest fs8` runs a 640×480×8 exclusive-mode flip-chain animation and checks the pacing;
- `ddtest win` runs a windowed primary with a clipper (and checks that the program's own GDI drawing into the window stays);
- `ddtest mouse` checks the mouse translation (run it with `display=borderless`; with `wincaller.dll` next to it and the Windows folder writable, it also checks that a Windows module's call reaching dd2d9's hook isn't translated);
- `ddtest audit borderless` and `ddtest audit window` (run with that `display` in `dd2d9.ini`) take fullscreen the ways games do and check where the picture lands on the real screen, and that every way of asking for the screen's size gives the game's mode;
- `ddtest fuzz` runs thousands of random blits (8, 16 and 32-bit, colour keys (ranges in video memory, compared colour by colour; in system memory, as `ddraw.dll`'s software blitter, single colours), mirroring, stretching, overlapping copies, surfaces 65535 pixels wide and tall) against a reference implementation;
- `ddtest gpu2d` checks blits and fills drawn on the GPU against a model of them (run it with `gpu2d=on` and `off`);
- `ddtest scale` (with `resolution=2x`, say) checks that Direct3D drawn larger reads back as at the game's size, keeps DirectDraw's drawing over it in place and is shown with its larger picture's detail; `ddtest scale aspect` (with `aspect=4:3`) where the picture lies.

`build/focustest.exe [paintfg]` runs a 640×480×16 exclusive-mode flip chain for a minute, to be switched away from and back to (Alt+Tab); each second it writes the frames flipped and whether the window is minimized to `focustest.txt`. `paintfg` takes the foreground back in the window's `WM_PAINT`, as Need for Speed III does: switched away, it must stay away.

`build/gditest.exe`, run beside `build/winmm.dll` and `build/ddraw.dll` (under Wine `WINEDLLOVERRIDES="ddraw,winmm=n,b"`), is a GDI game going fullscreen as Pajama Sam 2 does: it checks that the loader brought dd2d9 in, that `ChangeDisplaySettingsA(640x480)` succeeds, that the game sees a 640x480 screen and window, that what it blits to its window with `BitBlt`, `StretchBlt`, `StretchDIBits` (palette indices) and WinG's `WinGStretchBlt` (when there is a `wing32.dll`, as under Wine) is on the screen scaled, where the image is, that the mouse is mapped, that the window covers the screen again when something other than the game (a window manager) shrinks it, and that `ChangeDisplaySettingsA(NULL)` brings the desktop back. It writes `gditest.txt`.

`build/d3d7test.exe [w h [bpp]] [3d] [gamma]` renders a Direct3D 7 triangle with DirectDraw fills and GDI text on top (`3d`: without), then flips; `gamma` sets an inverting gamma ramp. It writes `d3d7test.txt`.

`build/di8mouse.exe` reads the mouse as a game does, through DirectInput 8 (`di8mouse 7`: DirectInput 7; `com`: made through COM) with a buffer of 16 entries read once a frame, and writes each second's entries, distance and overflows to `di8mouse.txt`: move a 1000 Hz mouse fast for its 10 seconds, with `mousemerge=on` and `off`, to see the difference. `di8mouse auto` needs no hand: it sends 3000 moves at 1000 a second itself and passes when they come merged.

All checks pass under Wine 11 (wined3d, Xvfb). `tools/runtests.sh [build folder]` runs them all that way (ddtest's modes, d3d7test in 16 and 32 bits, gditest, statetest, shimtest, di8mouse), each in a fresh folder with the `dd2d9.ini` it needs, and prints each run's passes and failures; see the script's first lines for its settings. It then runs ddtest and d3d7test four more times behind `dfshim.dll` (next paragraph), for the paths of GPUs unlike the machine's own, and `losstest` (below). With `D3D9DLL=/path/to/d3d9.dll` the runs are on that Direct3D 9 in place of Wine's (DXVK's 32-bit `d3d9.dll`: all pass on DXVK 3.2 over Mesa's lavapipe), and with `DPI=144` at 150% scaling.

`build/dfshim.dll`, copied beside a test as `d3d9.dll` (with `d3d9=game`, and under Wine `WINEDLLOVERRIDES=d3d9=n,b`), is a Direct3D 9 without `INTZ` but with `DF24` and `DF16`, as older Radeons and Intel's GPUs have them: the system's, its `INTZ` hidden and those two made as `INTZ`. It writes a line to `dfshim.txt` as it is loaded and, at the end, the depth textures it made. `d3d7test` and `ddtest` pass through it (`d3d7test` at 16 and 32 bits, with antialiasing and `depth24=on` too). With the `DFSHIM` environment variable set to `nodepth` it has no depth texture at all (no Z buffer DirectDraw can read back), with `nops` no pixel shaders, and with `clip` it clips the depth of transformed vertices to 0 to 1 as DXVK does on most Vulkan drivers (crudely: a draw with such a depth outside that range isn't drawn at all, and `dfshim.txt` counts them); words together, separated by commas, for several. It also loses its devices when a test tells it to (`DfshimLose`), which Wine's Direct3D 9 never does: lost, then asking for a reset, and a `Reset` refused on any thread but the one that made the device, as on Windows.

`build/statetest.exe` (with `display=borderless`) checks state that outlives what set it, or is dropped too soon: one device's lights in the next, fog after another kind of fog, a depth fill waiting for a larger target, a texture's smaller level written alone, and the like. It writes `statetest.txt`.

`build/logtest.exe` crashes in the ways games do (each time in a copy of itself: a write to nowhere, a division by zero, a call to nowhere, a stack that ran out, a stack pointer off the stack) and checks what the log says of each. It writes `logtest.txt`.

`build/losstest.exe` writes `losstest.txt`. `losstest loss` (behind `dfshim.dll`) loses the Direct3D 9 device (`d3d9ex=off`; has a 9Ex one hang) under games that use their threads differently (everything on one thread; DirectDraw and the device set up on a thread that never draws, as Need for Speed III does, lost before the first frame and later; that thread changing the display mode; a game that only blits; with 9Ex, no device to be had for 3 seconds, as while a driver restarts) and checks that the picture comes back, by a reset on the device's own thread or a new device, with no reset refused and no wait for a thread that doesn't draw. `losstest threads` has four threads create, fill, lock, blit and release surfaces at once while another draws with Direct3D and flips, and checks every value read back; behind `dfshim.dll` it does it again with the device lost twice on the way. `losstest threads3d` uses Direct3D from two threads: a device for each (the second on a render target of its own), the game's one device from two threads in turn (a state one thread sets is drawn with by the other), and textures made and filled on one thread while the other draws with them; then each again with the device lost twice. The script runs these with the game's threads on one processor (`cpus=1`, the default) and on all of them (`cpus=0`). `losstest cpus N` (with `cpus=N` in `dd2d9.ini`) checks how many processors the program is told of, that its own threads really run on that many, that the threads of Direct3D 9, of the sound and of dd2d9 itself are left on all of them, and that the program's own affinity calls are translated. `losstest stall` (behind `dfshim.dll` with `DFSHIM=fifo`, a Direct3D 9 whose presents wait for the refresh though asked not to) checks that a game flipping without vsync doesn't wait for them, that a 2D game that floods the GPU still has its frames shown, and that a windowed game isn't held to the refresh. `losstest soak [seconds [case]]` makes, draws with and releases the same things over and over, 8 seconds each unless given (surfaces, textures, devices, Direct3D 1 and 2's objects, display modes, whole games from window to last `Release`, and, behind `dfshim.dll`, lost devices), and checks that the program's memory, address space, handles, threads and live Direct3D 9 objects level off. For an hour of one of them: `losstest soak 3600 textures`. (Not on DXVK, which kept some 20 MB of address space of every device released when tried with Mesa's lavapipe, without dd2d9 too.)

`tests/wine/` runs Wine's own ddraw tests (expectations confirmed on Windows) against a build and compares the result with a baseline; see `tests/wine/README.md`.

`tests/sdk/` runs the DirectX 7 SDK's samples with dd2d9 and with Wine's own ddraw and compares screenshots of the two (`run.sh`, then `compare.py`; the samples' locations are set in `run.sh`).

`build/ddbench.exe` measures performance and writes `ddbench.txt`: `ddbench blit` (blitter throughput), `ddbench flip <w> <h> <bpp>` (a sprite game loop), `ddbench window` (small updates to a windowed primary), `ddbench compose <w> <h>` (a windowed game's frame composed off the screen), `ddbench zlock [w h]` (Direct3D frames with small and whole locks of the Z buffer). With `log=1`, the presenter logs every 10 seconds how much of the frame it converted and how long the game waited for it.

`build/d3dimbench.exe [seconds]` checks and times Direct3D 3-6's CPU vertex pipeline: ProcessVertices with lights, fog and clipping (and odd vertices: NaN, infinities, zero normals), a lit sphere drawn with DrawIndexedPrimitive (whole, and a row at a time through IDirect3DDevice2, which transforms only the vertices each draw uses), 2048 small DrawPrimitive calls of transformed vertices a frame (the cost of a draw), one texture drawn with colour keying on and off in turn (and the key checked transparent only with it), and execute buffers (a TRIANGLE instruction per row, per triangle, and cut by the near plane), and checks that consecutive TRIANGLE instructions draw the same pixels as drawn one by one. It writes `d3dimbench.txt` with a hash of each part's output, the time spent in the drawing calls, the transformed vertices (`d3dimbench-tl-*.bin`) and images (`d3dimbench-*.raw`, 256x256 32-bit): two builds meant to give the same output are compared by those.

`build/fmtprobe.exe` asks whatever `ddraw.dll` it loads and writes the answers to `fmtprobe.txt`: run beside dd2d9's it shows dd2d9's, and without it Windows' own (on XP with a card of the time, or on today's Windows). The first part:

- the texture formats each Direct3D 7 device and Direct3D 3's and 2's hardware and software devices list;
- whether luminance, alpha-only, bump-map and 1- and 4-bit palettized surfaces can be made as textures, as plain surfaces and as render targets (a new device on them, `SetRenderTarget` to them);
- what plain 1-, 2-, 4- and 8-bit surfaces do (pitch, fills, a DC with and without a palette, palettes of other sizes, blits);
- `SetRenderTarget` and the target the device then has, and what each target format holds after a clear;
- which 8-bit layouts are made with the display in 256 colours (it sets that mode for a moment).

With DirectX 7 present a second part follows:

- the registry keys and files Direct3D's device lists depend on, every device list and Z-buffer format, and the caps as hex words;
- reference counts, `EnumSurfaces`, texture-management calls and palettes;
- stretched, clipped and overlapping blits (which source pixel each destination pixel takes);
- clears through Direct3D 1-3's viewports, and each device's default states;
- exclusive mode step by step (`TestCooperativeLevel`, lost surfaces, the window's messages, gamma ramps; it changes the display mode several times);
- Z buffers with stencil in layouts no device lists: where they are made, and what each device does with one of 15 bits and 1 of stencil;
- surfaces of very many pixels (up to 65535x65535: slow where memory is short);
- the words clears and draws leave in Z buffers of 16, 24 and 32 bits;
- colour-key ranges in blits and overlays; overlays' bob, field flips, alpha flags and effects, and the colour controls; the video port container; Z buffers whose depth and stencil share bits; the device window's mouse messages; `DDSCAPS_OWNDC`; exclusive mode's activation and focus loss (the system's settings, the flip chain, Alt+Tab's key-up, a suspend request, `CheckFullscreen`); YUV surfaces and their fills; which windows a windowed primary's blits show in; the gamma calibrator (`fmtcal.dll` beside the probe, registered under `HKLM` while its section runs, which takes an administrator's rights); the primary copied to the clipboard on PrintScreen (`EnablePrintScreen`, set under `HKLM` while its section runs, and put back); GDI's palette of an 8-bit screen beside DirectDraw's palettes;
- some 300 calls with missing or invalid arguments;
- what Direct3D draws: every texture operation, blend factors, the alpha test, filtering, fog and lights with Direct3D 7, Direct3D 2's lights and fog, the pixels triangles, lines and points cover at fractions of a pixel, execute buffers, and the extents and clip status draws leave;
- every state, flag and call of the interfaces' headers those left out: shading, depth, stencil, colour keys, every texture format, mipmaps, texture coordinates, bump and cube maps, vertex blending, clip planes, vertex buffers, state blocks, `CreateSurface` with each capability bit, copies between the formats, clippers and lists. [`re/spec/measured.md`](re/spec/measured.md) has what Windows answered and what dd2d9 does otherwise.

Each section of the second part, and each of those calls, runs in a process of its own (`fmtprobe section N`, `fmtprobe try N`), so a `ddraw.dll` that crashes or hangs in one loses only that one, and the file says so. `fmtprobe only 40 41` runs just those sections. `tools/check-old-cpu.sh` checks that it keeps to a Pentium II's instructions, before it goes to such a machine. The probe runs on Windows 98 with DirectX 6 too (a Pentium Pro or later), where it leaves Direct3D 7 out; `fmtprobe dx6` (or a copy named `fmtprobe-dx6.exe`) does so anywhere, and writes `fmtprobe-dx6.txt`.

`build/dx9mix.exe` is a Direct3D 9 game that also uses DirectDraw (for the video memory, a splash screen, a primary it keeps), and checks that its own device works as if it were alone. Results go to `dx9mix.txt`.

`build/locktest.exe` measures how long a thread waits for dd2d9's lock beside one that never pauses (two of a game's threads, or the presenter), with Windows' critical section alone and with dd2d9's turns. Results go to `locktest.txt`.

`build/wintests.exe` runs `tools/runtests.sh`'s runs on Windows itself: put it in a folder with that script and the build's `.exe` and `.dll` files in `bin`. Results go to `results\results.txt`; `wintests default mouse` runs just those.

`build/reloadtest.exe [dll]` frees and reloads dd2d9 (by default `ddraw_.dll`) while the game window stays subclassed, as a wrapper loading dd2d9 under another name may do.

`build/shimtest.exe [call]`, with `build/fakeshim.dll` beside it, runs dd2d9 under a stand-in for Windows' compatibility shims: `fakeshim.dll` hooks ddraw.dll's `GetProcAddress` import as it loads and, when called, patches the program's import again and passes calls on to what it found there, as the shim engine did to N.I.C.E. 2's setup (with a jump, or with a call given `call`). It writes `shimtest.txt` (`shimtest-call.txt`), which ends in `ALL PASSED` when `GetProcAddress` calls return with the shim's answers; a file that stops before its last line means the process died in a loop between the two hooks.

### Reverse-engineering notes

`re/` has the vtable map of XP SP3's `ddraw.dll` (5.3.2600.5512), with naming scripts for Ghidra and IDA. `re/spec/` describes, from its decompiled code, what each method checks and in which order, with the differences from dd2d9 that remain; `measured.md` there is what three versions of Windows did when asked, and `unmeasured.md` what is still open. [`CHANGELOG.md`](CHANGELOG.md) explains every change and which game or test showed the need for it (before 2.0.0: [`docs/CHANGELOG-1.x.md`](docs/CHANGELOG-1.x.md)).

---

## How dd2d9 is made

dd2d9 is developed with AI assistance for the reverse engineering (reading Windows XP SP3's `ddraw.dll` disassembly) and for writing a good part of the code. I direct the work, review the changes and test them, and nothing ships just because it compiles.

What keeps it honest is that behaviour is checked against the original and tested mechanically:

- **Windows XP SP3 `ddraw.dll`:** method checks, return codes and their order follow the decompiled XP SP3 binary (`re/spec/`), verified directly against native `ddraw.dll` with `build/fmtprobe.exe` across Windows 98, XP and modern Windows.
- **Wine and DirectX 7 SDK:** `tests/wine/` runs Wine's `ddraw` test suite against dd2d9, and `tests/sdk/` compares DirectX 7 SDK sample screenshots against Wine's `ddraw`.
- **Regression and sanitizers:** `tools/runtests.sh` (running `ddtest`, `d3d7test`, `gditest`, `statetest`, `losstest`, `logtest`, `shimtest`, `di8mouse` and `dfshim` under wined3d and DXVK), `d3dimbench` output hashes, native ASan + UBSan pixel/blit checks (`tools/san_pixels.sh`), and `-Dubsan=true` Win32 builds.
- **Games:** real games, VM checks and user reports. [`CHANGELOG.md`](CHANGELOG.md) records each fix and what showed it.

---

## Credits

Thanks to **KyoriAsh** for testing dd2d9 with many lesser-known games, for running tests on
older versions of Windows in virtual machines to show how the original `ddraw.dll` behaves,
and for his help throughout.

## License

MIT, see [LICENSE](LICENSE). dd2d9 contains no Microsoft code or binaries.
