# Changelog

Each entry says what changed and, for behaviour fixes, the game or test that showed it,
so a later change doesn't undo it without knowing why.

## 2.5.3
Everything of `ddraw.dll`'s and Direct3D's that earlier versions had only read or worked out was asked of Windows XP SP3, of Windows 98
with a Voodoo3 and of Windows 11 (`fmtprobe`'s sections 45 to 75; the answers are in `re/spec/measured.md`). Where dd2d9 did
otherwise, and a game could see it, it now does as they do:
- **Fog set by the light states of Direct3D 2 and 3 is linear between its start and end, whatever its mode is.** dd2d9 made
  `D3DFOG_EXP` and `D3DFOG_EXP2` of the modes so named. With an end before the start there is no fog before the start, and with both
  alike none before and all of it from there on. A lit vertex of Direct3D 1 or 2 isn't fogged with no mode set.
- **Texture coordinates wrap (`WRAPU`, `WRAPV`, `WRAP0` to `WRAP7`) on every Direct3D 9.** The state was left to it, and Wine's
  has none, so a texture ran backwards across the seam of a cylinder or a sphere. dd2d9 does it itself now.
- **Projected textures are divided by the coordinate their count names.** They were divided by the one before it since
  2.0.0, with the texture stages done by dd2d9's shaders; transformed vertices take their own last coordinate. `D3DTTFF_COUNT1` goes through
  the texture's matrix.
- **A material with a power of 0 has no highlight of its own**: that of the last power above 0, or none. It was white all over.
- A spot light's falloff never makes it brighter than the light is: some drivers' own (Intel's) let it. dd2d9 works out
  the light of the vertices then.
- 1-, 2- and 4-bit palettized textures have their pixels in the right order: each two, four or eight neighbours were swapped.
- `SetLOD` holds on a hardware device for textures that aren't minified too, as `MAXMIPLEVEL`.
- A texture mapped by the reflection vector with `D3DRENDERSTATE_LOCALVIEWER` off is mapped by the normal, on Wine's Direct3D 9 too.
- `D3DTOP_PREMODULATE` multiplies by the next stage's texture.
- `ProcessVertices` passes a vertex's own specular colour on where no highlight is made, and projects a vertex that is past
  a side of the viewport but not far past it.
- The clip status counts the user clip planes in the order they are enabled, and the extents are of what they leave.
- Direct3D 1 to 3: clearing the Z buffer with a background depth surface copies it in, on the software devices; `D3DOP_SPAN` draws
  nothing.
- `CreateSurface` takes `DDSCAPS_VIDEOPORT`, puts an execute buffer in system memory, and refuses the `dwCaps2` bit Windows
  refuses; a texture of an unknown FOURCC in video memory is `DDERR_UNSUPPORTEDFORMAT`. `GetInfo` answers `S_FALSE` on a hardware device.
- Tests: `ddtest mesh` and `ddtest texops` hold all this against what Windows drew and answered. `fmtprobe` has 31 sections more, and
  `re/spec/unmeasured.md` lists what no machine at hand can answer.

## 2.5.2
- **MDK's Direct3D versions (`MDKD3D.EXE`, `MDKA3D3D.EXE`) no longer crash at the start.** The hardware device's
  description named fields no driver of the time did (its transform, lighting and clipping caps, and the most
  vertices it takes), and MDK sized its execute buffers by them: 1 KB for the 40 KB it then writes. The fields
  named are now the ones XP and Windows 98 name with a Voodoo3, and XP in VMware (`fmtprobe`).
- **The extents execute buffers give back (`D3DSTATUS`) are as large as `ddraw.dll`'s.** They were a pixel short on
  each side for vertices transformed, so a game that clears and redraws only what they cover could leave a
  line behind. `GetClipStatus` gave them short too, and left out the part of a triangle the screen's edge cuts,
  transformed vertices (Direct3D 2 and 3), and the first draw after a `SetClipStatus` (Direct3D 7). All of it as
  measured on XP and on Windows 98 with a Voodoo3 (`fmtprobe`'s section 44).
- **The alpha test takes an alpha equal to its reference for equal** with Wine's own Direct3D, whose test took
  some a hair above it: `D3DCMP_EQUAL` drew nothing, `D3DCMP_LESSEQUAL` left those pixels out and
  `D3DCMP_GREATER` drew them. Done by dd2d9's pixel shader now, in the 256 steps the reference has, as XP and a
  Voodoo3 do it (`fmtprobe`'s section 40). Not with `gpups=off`.
- An indexed draw of transformed vertices from a large buffer looks only at the vertices it uses: 10 microseconds
  a draw rather than 150 with 65,534 vertices in the buffer.
- Tests: `losstest soak` is new: a minute of making, drawing with and releasing the same things, after which the memory,
  handles and Direct3D 9 objects must have levelled off. `ddtest` holds lights, texture operations, the pixels
  triangles cover, the alpha test and the extents against what XP SP3 drew and answered. `fmtprobe` asks for those (sections
  40 to 44), takes a list of sections (`fmtprobe only 40 41`), and runs on a processor without SSE again.

## 2.5.1
- **A window moved over another of the program's no longer leaves its picture in it.** With the primary's clipper
  on one window, the picture that follows another as it moves (since 2.5.0) went through that clipper: the
  window moved lost its picture and the other got part of it (`ddtest`). The picture is also kept where the
  blit that was to cover it fails, and isn't moved on by where the window was before full screen.
- **A thread of the game is no longer starved by another that draws without a pause.** Windows gives a lock to
  whoever comes first, which was the thread that had just left it. Since 2.5.0 the game lets the thread that
  shows the frames in; now also another of its own threads, once that has waited for a millisecond
  (on Windows 11, beside a thread that never pauses: 17 frames in 2.5 seconds before and 149 now in
  `losstest threads3d`, and 8 turns a second before and 824 now in `locktest`).
- PrintScreen (`EnablePrintScreen`) is copied where another program has the clipboard open at that moment, as
  clipboard managers do: tried again for a tenth of a second.
- A `YUY2` or `UYVY` texture with no memory named is made in system memory, as `ddraw.dll` goes on to its
  emulation layer where the driver has none. It was refused (`DDERR_UNSUPPORTEDFORMAT`).
- A gamma ramp changed on a frame the GPU then failed to convert reached only the part of the picture that had
  changed.
- Faster on the CPU: the clip status of transformed vertices (Direct3D 7, each draw) in about half the time, strided
  vertices gathered in a tenth of it, `IDirect3DViewport::TransformVertices` by up to a tenth.
- Tests: `locktest` is new. `d3dimbench` draws from strided data and times `TransformVertices`. `ddtest`'s
  PrintScreen and `mousemerge` checks are tried again where something else on the desktop came between,
  and those of a new device's first frames wait for them on a busy machine.

## 2.5.0
- **On Windows, the GPU lights vertices.** Windows refused dd2d9's lighting vertex shader (since 1.12.0):
  it used `_sat`, which vertex shader 2.0 doesn't have, and 17 static flow instructions where 16
  are allowed; Wine and DXVK let both through. Direct3D 3 to 6 draws of untransformed vertices, and
  Direct3D 7 ones with more than 8 lights, blended vertices or generated texture coordinates, were
  transformed and lit on the CPU there: `d3dimbench`'s draws of them are two to eight times as fast
  on an Intel notebook now. `dfshim.dll` refuses such a shader now, as Windows does.
- **On Windows, a Direct3D game that flips without vsync is shown as smoothly as it draws.** The
  thread that shows the frames waited for locks the game gave back only to take again at once, and
  Windows gave them to the game: on an Intel notebook, 5 frames a second reached the screen of
  the 700 drawn (`losstest stall`). The game lets it in now when it is waiting: 60 a second.
- **A windowed program's drawing shows in whichever of its windows it draws into**, as on XP
  (`fmtprobe`'s section 39, measured with the Voodoo3 and in VirtualBox): a second window beside
  the one given to `SetCooperativeLevel`, a child window (its parent beside it is left alone, and
  was painted over before), one of a `WS_CLIPCHILDREN` parent, and one no clipper or
  `SetCooperativeLevel` ever named. dd2d9 showed only the window given to `SetCooperativeLevel`.
  A window nothing was drawn into yet keeps its own look rather than turning black. Not where XP
  drew too: the desktop and other programs' windows.
- **A window moved takes its picture along.** It turned black until the program drew again.
- An unchanged frame isn't shown again over what a windowed game draws in the same window with
  another graphics API: a Direct3D 9 game that kept a DirectDraw primary had its picture and
  dd2d9's taking turns (`dx9mix`).
- **A picture drawn once into a window that was just made, resized or shown again is there at once.** Under Wine
  the window's own blank image could come over it a few dozen milliseconds later, and dd2d9 showed
  the picture again only at its next refresh, a quarter of a second on: a menu or a still screen
  flashed white. For that first quarter of a second it is shown again every 30 ms.
- Tests: `wintests.exe` runs `tools/runtests.sh`'s runs on Windows itself. `dx9mix` checks a Direct3D 9
  game that also uses DirectDraw. `fmtprobe` asks which windows a windowed primary's blits show in,
  and runs on Windows XP and 98 and on processors without SSE2 again (the newer toolchain had marked
  it for Windows Vista, and its `printf` is built with SSE2).
  `ddtest desktop8` allows a new window's blank moment.
- Tests on Windows: `dfshim.dll` stands before Direct3D 9's objects rather than patch the method
  table they share, which ended in a stack overflow there. It writes down where a crash was. A DF24
  or DF16 stand-in is cleared with its stencil. `gditest` asks for the real cursor where Windows
  has one function for both, `losstest threads` takes the frames one processor's time slices allow,
  and `gpups=off` skips the fog checks Intel's driver takes from z. `losstest` allows what a real
  mode change and Windows' time slices do, and times the presents' waits under Wine only: Windows'
  compositor has no queue for them.

## 2.4.1
- **A movie over a frame the GPU drew doesn't flicker** (Rockman X3's intro, since 2.0.0). dd2d9
  presents an unchanged frame again four times a second, but not over a movie Windows' player
  shows in the window. A frame `gpu2d` or Direct3D drew counted as changed each time, and blanked
  the movie. Nor is one presented over another DirectDraw object's newer frame in the same window
  any more (`ddtest mouse`).
- Tests: `losstest loss` takes the adapter away for 3 seconds, as a driver that restarts does
  (`dfshim.dll`'s `DfshimGone`), and checks that a new 9Ex device draws once it is back.
- Tests: with `gpups=off` on DXVK, `ddtest texops` and `statetest` failed on table fog, which is then
  Direct3D 9's own. DXVK takes it from w on transformed vertices whatever the projection
  (`statetest` says so and expects it), and reads a projection without a far plane as no
  perspective (`texops` has one now). `README.md` says what `gpups=off` means for such games.
- Tests on a real display: `gpu2d` and `gditest` looked for a scaled picture where the display had
  been switched to the game's mode, and run with `display=borderless` now; `gditest` skips the
  check a 640x480 mode of the display's own makes meaningless; `ddtest` gives a window manager
  time to restore the window, and skips the check of a held Alt where Wine lets go of it.
  `tools/runtests.sh` says that a tiling window manager fails the window checks.
- Tests beside a desktop's other programs: `ddtest desktop8` follows its window where a window manager
  moves it, the PrintScreen checks wait for a clipboard another program has open, and the
  `mousemerge` ones are skipped where the display moved the pointer too and the moves' sum says so.
  `ddtest overlay`'s windowed check follows its window as well, and `desktop8` says what it saw,
  when and in which window, where it fails. Another window open there gets the focus as the test's
  is minimized (Deskpad, Openbox): `ddtest mouse` waits for its window to be back in front, and
  `default` skips the activation checks that can't hold then, saying so.
- `tools/runtests.sh` says when a test program stopped early and counts that as a failure (each one
  ends its results with a line of its own now). It passed for a run with nothing failed.

## 2.4.0
- **dd2d9 draws through a Direct3D 9Ex device** (`d3d9ex=on`, the default). Windows takes a
  Direct3D 9 device away at Alt+Tab and at a change of the display mode, and dd2d9 then had to
  reset it, on the one thread allowed to, and upload everything again. A 9Ex one stays. Hung or
  removed (the driver restarted or updated), it is made anew by whichever thread finds it so.
  Where there is no 9Ex, or it makes no device, dd2d9 goes on with Direct3D 9; `d3d9ex=off`
  uses that always. DirectDraw's own lost surfaces are as before: games expect them.
  - 9Ex has no managed textures. The ones dd2d9 writes from the CPU are there a copy in system
    memory and one in video memory, brought up to date by Direct3D (`src/gpukept.h`): what a
    managed texture does itself.
  - The log says `D3D9Ex device created`, and when `Present` answers that the display mode
    changed or the window is covered.
  - `dfshim.dll` offers 9Ex too, and hangs its devices; `tools/runtests.sh` has the `dx9-` runs for `d3d9ex=off`.
- **Alt+Tab minimizes the game before the desktop's display mode is restored,** not after it as
  `ddraw.dll` does. Restoring it can take a quarter of a second and more, and a game that takes
  the foreground back while its window isn't minimized did so meanwhile: Need for Speed III at
  800x600 came back in front half a second after each Alt+Tab. The log also says when a game's
  window is restored in the background, and whether its own thread did it.
- **A game whose splash window is in front as it takes exclusive mode stays in fullscreen.** Windows
  sends `WM_ACTIVATEAPP` before it changes the foreground window, which was still Nerf
  ArenaBlast's splash window: dd2d9 took that for a dialog of the game's in front, told the game it
  was in the background and minimized it, and the game went on in its software window, behind the
  others. As with `ddraw.dll`, an activation counts for nothing until `SetCooperativeLevel` has
  the window in the foreground (`ddtest audit`, M).
- **No device could be made: tried again from the start.** While a graphics driver restarts no kind
  of device can be made, and the next try, two seconds later, used the same Direct3D 9 object,
  which doesn't see an adapter that went away come back. It is a new one now, 9Ex first.
- **A texture's smaller mipmap level written alone is shown.** Direct3D 9 only notices writing to
  a texture's first level by itself, so the change stayed on the CPU until the first level was
  written too (`statetest`).

## 2.3.2
- **Direct3D fixes**, each shown by a new check in `statetest`, `ddtest texops` or `di8mouse`:
  - The lights a game left on in one device lit the next one's scene too.
  - `TEXTUREFACTOR` (and the other constants of the pixel shaders) changed just before a draw
    without a shader, one with vertex fog, kept its old value in the draws after it.
  - Table fog by z on transformed vertices came out wrong after table fog by w (all fog, in the
    check).
  - A `DDBLT_DEPTHFILL` waiting for the next draw was lost where that draw's, or `Clear`'s,
    target is smaller than the Z buffer.
  - `MODULATEALPHA_ADDCOLOR`, `MODULATECOLOR_ADDALPHA` and their inverse forms gave wrong
    colours with `TFACTOR` or a complement as the first argument.
  - Direct3D 6: an optimized vertex buffer processed again with `ProcessVertices` was drawn as
    it was before.
  - Direct3D 1–3: one `TRIANGLE` instruction over the vertices of two `PROCESSVERTICES` lit both
    with the second one's matrices and drew the first at the second's place.
- **DirectDraw fixes:**
  - `GetClipList` answers in the game's display mode where that is shown scaled or in a window
    (`display=borderless`), as the other window functions do; it gave the desktop's size.
  - A blit onto a FourCC surface whose clipper leaves nothing, or a part, encoded the rest of
    the rectangle again too, which changes it a little each time.
  - `EnumSurfaces` compares overlays' colour keys, and `Lock` tells of them, as `ddraw.dll`.
  - An unreasonable back buffer count is refused (it ended the game), and running out of memory
    is an error code in more places.
  - A window hidden while the game was minimized is shown again if the game leaves exclusive
    mode meanwhile.
- **`mousemerge` with absolute axes** (`DIPROP_AXISMODE`, `DIDF_ABSAXIS`) added coordinates up as
  if they were distances; the last one is kept now.
- **`cpus` leaves a recorder's capture on any processor** (OBS Studio's `graphics-hook`), as it
  does the display driver's threads.
- **A game that runs out of stack leaves a line in the log.** A call that goes round in a loop
  (Need for Speed: High Stakes' window procedure) ended the game with nothing in the log about
  it: too little stack was left to write the line with. It is now written with what is left, and
  on Windows Vista and later some is kept back for it (`logtest`).
- **An error the game handles over and over takes one entry in the log.** The same one at one place
  used up all five the log has room for, and a crash after it left nothing.
- **The crash log's list of calls checks that code can be read** before it looks at it: code
  protected or unloaded since cost the rest of the entry.
- **Less work:** exactly doubled blits copy 8 or 16 pixels at a time; the part of a surface GDI
  drew on is copied back with SSE2, and overlays' destination key looked for so; textures on
  stages after the first disabled one aren't made or sent; one vertex declaration set a draw.
- **Source:** the settings files, the log, the crash log, `cpus`, `dpiaware` and the clock were
  the same code twice, here and in gl2d9, and had begun to differ. They are now one, in
  `shared/`, the same in both repositories. `src/gpuint.h`, which nothing included any more, is
  gone.

## 2.3.1
- **Fixed occasional hitches of about two refreshes in games that flip without vsync and read
  their frame back (DXVK on X11).** Where the Vulkan driver has no immediate mode, presents
  wait for the refresh though asked not to, which 2.3.0 paces them for once it notices. DXVK's
  `Present` can return at once all the same, and the next call that waits for the GPU then
  waits for the refresh in its place: a game's `Lock`, with the device held (wrapbench's
  `d3d7-lock`: 23 ms at worst, two refreshes at 85 Hz). The presenter now also times when each
  present has gone through (event queries around it, `Gpu::PresentWaited`), and notices presents
  of which only every other one waits. A GPU that takes most of a refresh over every frame is
  told from the refresh's wait, and left as it was. `tools/san_pixels.sh` runs all of it
  against a queue at 60, 85 and 144 Hz.
- **The log says where a frame's time went.** The presenter's line every 10 seconds adds how
  long the device was waited for and held, and a second one how long presents waited for the
  screen.
- **Faster on the CPU, with SSE2:** the primary's colour controls without pixel shaders (about
  2.5 times), overlays' destination alpha, alpha surfaces and edge blending (10 times and
  more).
- **Less work per draw:** pixel and lighting shaders are found by a key of fixed size, the last
  one used first, without an allocation for each look-up.
- **Source:** the presenter's loop and Direct3D's `Draw` are split into named steps, `gpuint.h`
  into a header for each subject, `d3d7test` and `ddtest`'s longest functions into one for each
  check; the test programs share their helpers (`tests/testutil.h`), and the performance
  counter is read in one place. What changed before 2.0.0 is in `docs/CHANGELOG-1.x.md`.

## 2.3.0
- **`resolution=` draws Direct3D 3–7 at more pixels than the game's mode has.** `2x` to `8x`,
  `desktop`, or a size to reach (`1920x1080`); `scale` is the same setting. Render targets get
  a second image so many times as large, Z buffers are made that size, and viewports, clears,
  depth fills, transformed vertices, points and lines follow. DirectDraw keeps the game's
  size: blits, fills, `Lock` and `GetDC` read the larger image averaged and write into it
  only where they changed something, so a HUD doesn't blur the 3D around it, and the
  presenter shows the larger image. Modes smaller than the desktop are scaled in a borderless
  window. 8-bit targets stay at the game's size. Tested with `ddtest scale`, on its own, with
  `antialiasing=4` and without `gpu2d` and `gputl`.
- **`aspect=` shows a fullscreen game in a shape of your choice** (`4:3` for 320x200,
  640x400 or 1280x1024, as a CRT did), in borderless and window modes; the mouse follows.
- **Fixed ~6 ms stalls in games that flip without vsync (DXVK on X11).** Where the Vulkan
  driver has no immediate mode, presents wait for the refresh though asked not to; two a
  refresh each waited half of one holding the device, and the game's next draw with it. The
  presenter notices that and presents once a refresh from there on, on a schedule that each
  wait felt corrects, so that a frame is always queued ahead of the refresh and none is
  missed (`src/presentpacer.h`; `tools/san_pixels.sh` runs it against such a queue at 60, 85
  and 144 Hz: under 1% of refreshes without a new frame, the device held under 3% of the
  time, 42% before).
- **Fixed choppy display of games that flip as fast as they can.** Thousands of frames a
  second drawn on the GPU, few of them shown, filled its queue, and the frame to show waited
  behind them all (wrapbench's `2d-fill`: 20 ms stalls and about 20 frames a second on the
  screen at 11,600 fps). A game that doesn't wait for its flips is now held back while the
  GPU is more than a few milliseconds behind it (`Gpu::KeepUp`): in the same test on a
  software Direct3D 9, 349 frames shown in 10 s where 2.2.3 showed 40, and stalls of at most
  90 ms where they reached 860. `losstest stall` checks it.
- **The lighting vertex shader takes vertex blending, user clip planes and generated or
  transformed texture coordinates** (`D3DTSS_TCI_CAMERASPACENORMAL`, `POSITION`,
  `REFLECTIONVECTOR`; `D3DTSS_TEXTURETRANSFORMFLAGS`, projected too): Direct3D 7 draws with
  more than 8 lights no longer go to the CPU for them, nor ones with table fog to the fixed
  pipeline. The variants are made from the one shader, with its switches settled for the
  draw so that they fit `vs_2_0`.
- **Fixed blended normals with `NORMALIZENORMALS` lit on the CPU.** Each matrix's normal was
  normalized before the blend; their sum is, as in XP's lighting functions and Direct3D 9
  (up to 40 of 255 off). `ProcessVertices` too.
- **Windowed Direct3D games are no longer held to the refresh.** Each frame Blt to the primary
  waited for the present before it, which waited for the vblank with the device held; nor
  are fullscreen games without a flip chain. `ddraw.dll` never held them. Presents still come
  at vblanks. A game that runs too fast now has `fpslimit`. (`losstest stall`: presents held
  such a game up for 2.9 s of 3 before, 0.03 now.)
- **Fixed `gpu2d` losing colour fills with alpha 0** on targets with an alpha channel after a
  colour-keyed blit, **and dropping a flip chain back to the CPU** once its front buffer had
  been read.
- **Fixed a crash with a YUV overlay** where the GPU can't make its textures.
- **Partial updates of 16-bit primaries no longer wait for the GPU** with the device held,
  and a frame converted on the CPU after ones converted on the GPU is converted whole.
- **Tests.** `ddtest scale` and `scale aspect`, `losstest stall` with `DFSHIM=fifo`,
  `ddtest gpu2d` with 8-bit flip chains (their indices, and the screen before and after a
  palette change), `d3d7test`'s 14 scenes drawn by Direct3D 9 and by the lighting shader,
  `ddbench compose`. `runtests.sh` prints what Wine and dd2d9 said last when a program wrote
  no results. Wine's `ddraw1` and `ddraw2` tests build with llvm-mingw (clang 23 has no
  `offsetof` without `stddef.h`), and their baseline is recorded again: 386 of 423 sub-tests
  clean, one better than 1.11.3's (`test_compute_sphere_visibility`), none worse.

## 2.2.3
- **Fixed blinking HUD / flicker on 8-bit and 16-bit software primaries.** The presenter
  now copies raw 8-bit and 16-bit pixels before taking the GPU device lock (instead of
  reading the primary surface after waiting for the device or a staging lock), uses a
  3-surface `D3DLOCK_DONOTWAIT` ring for 16-bit full-frame uploads, restores the
  frame-drawn flag after offscreen 8-bit palette conversion so overlay tools still see a
  back-buffer draw call, and fixes two presenter bugs (redundant GPU resource teardown in
  `EnsureStaging` and double gamma passes after 16-bit GPU conversion).
- **Fixed Direct3D 3–7 frame-rate drops from 2.2.2's dynamic ring vertex buffer.**
  Removed the dynamic ring vertex buffer so non-static draws go straight through
  `Draw*PrimitiveUP` again (restoring `d3d7-tl`, `d3d3-exec`, and `d3d7-states`
  performance on DXVK), while keeping static GPU vertex buffers for Direct3D 6 and 7
  `Optimize` buffers with a larger 256K-index dynamic index ring and cached stream/index
  bindings.
- **Fixed Direct3D 7 Z table fog fallback without pixel shaders (`nops-d3d7-16`).**
  `DrawLit` now also checks Z table fog fallback and `D3DTSS_TEXCOORDINDEX` remapping
  after `UsePs` fails on devices without pixel shaders, avoiding an extra stage scan on
  every draw when `gpups` is active.
- **Tighter 32-bit colour-keyed sprite blit.** `KeyRow<uint32_t>` now uses a single
  `movmskps` mask extract with `__restrict` pointers.

## 2.2.2
- **Dynamic ring vertex buffer and broader GPU vertex buffer residency.** Non-static
  Direct3D 3–7 draws now stream through a dynamic `D3DPOOL_DEFAULT` ring vertex buffer and
  index buffer instead of `Draw*PrimitiveUP`; Direct3D 6 `IDirect3DVertexBuffer::Optimize`
  buffers are now backed by static GPU vertex buffers, and Direct3D 7 `Optimize` buffers
  stay resident on the GPU even when drawn through the lighting vertex shader (`gpulights` /
  `gpups` table fog).
- **Fewer CPU fallbacks in the lighting vertex shader (`gpumesh`, `gpulights`, `gpuexec`).**
  Multi-stage draws where a stage reads a different texture coordinate set
  (`D3DTSS_TEXCOORDINDEX != stage`, such as stage 1 sharing set 0) now stay on the GPU when
  `gpups` is active, and untransformed meshes with a perspective projection stay on the GPU
  under emulated W-buffering (`wbuffer=on`/`force`).
- **8-bit palettized and 16-bit software primaries converted on the GPU.** The presenter now
  uploads 8-bit palettized primaries as `L8` indices plus a 256×1 palette/gamma lookup
  texture (skipping index uploads on palette- or gamma-only changes) and 16-bit
  `R5G6B5`/`X1R5G5B5` primaries natively with hardware conversion and GPU gamma, falling
  back to the CPU path automatically where unsupported.
- **Tests.** Added `d3d7test` checks for optimized vertex buffers and multi-stage
  `D3DTSS_TEXCOORDINDEX` under `LitOnGpu` with table fog, and `ddtest mesh` checks for
  Direct3D 6 `IDirect3DVertexBuffer::Optimize`, stage-1 `D3DTSS_TEXCOORDINDEX`, and
  perspective `D3DZB_USEW` through `gpumesh`.

## 2.2.1
- **Direct3D 6 `ComputeSphereVisibility` matches Windows XP's `d3dim.dll`.** Inverts
  `world * view * proj * mclip` (respecting custom viewport clip windows), builds the six
  frustum planes from the unprojected corners, returns `D3DERR_INVALIDMATRIX` on singular or
  degenerate matrices, and uses XP's `0.5` intersection threshold.
- **SSE2 vertex, depth, readback, and FourCC paths.** Vectorized `MatMul`, `d3d7pipe`
  (`BlendPoint`, `ClipCodes`, `ComputeSphereVisibility` — also skipping the world transform
  when no user clip planes are active — and `Process`), `UploadDepth`, `RowFromGpu`
  unused-bit masking, `MarkYuvKey` (planar and packed YUV), and `EncodeColour` (DXT1–5).
- **Shared SSE2 palette lookup and matrix inversion.** Consolidated `NearestIndex` and
  `PaletteMap::Nearest` onto one 4-wide `_mm_madd_epi16` search (`BuildPaletteSearch` /
  `NearestPaletteEntry`) and shared `InvertMat4` between Direct3D 6 and 7.
- **Tests and specs.** Added scalar-reference parity checks in `tools/san_pixels.sh` for
  palette search, `MarkYuvKey`, and DXT1–5 encoding, added `RunComputeSphereVisibility` in
  `ddtest`, and updated `re/spec/d3d6-device.md` (`_SpanInit` MODULATE alpha confirmed;
  §8.6 `ComputeSphereVisibility`).

## 2.2.0
- **YUV video overlays decoded on the GPU.** Plain `YUY2`, `UYVY`, `YV12`, and `I420` overlays
  upload raw 8-bit `L8` Y/U/V planes and convert to RGB in the overlay pixel shader instead
  of decoding every frame on the CPU, with automatic CPU fallback where `L8` textures or the
  shader aren't available.
- **YUV video blits drawn on the GPU (`gpu2d`).** `YUY2`, `UYVY`, `YV12`, and `I420` blits
  onto render targets and exclusive flip chains (copies, stretches, mirrors, and source
  colour keys) run directly in pixel shaders on the GPU.
- **Keyed and mirrored blits from GPU render-target sources stay on the GPU.** `GpuSprite` now
  samples GPU render-target sources with coherent serial tracking across CPU uploads and GPU
  draws instead of triggering a CPU readback.
- **Optimized Direct3D 7 vertex buffers backed by GPU memory.** `IDirect3DVertexBuffer7::Optimize`
  buffers keep a `D3DPOOL_DEFAULT` `IDirect3DVertexBuffer9` copy and draw through a dynamic
  ring index buffer instead of re-streaming via `Draw*UP` each draw.
- **SSE2 YUV encoders and cleanup.** `EncodeYuv`, `EncodePlanar`, and `ExtractYuvPlanes` use
  SSE2 paths (checked against scalar reference in `tools/san_pixels.sh`); `gpu2d` and GPU
  overlay rendering were split into `src/gpu2d.cpp` and `src/overlaygpu.cpp` with shared GPU
  sync helpers extracted.

## 2.1.3
- **YV12 and I420 blits within one surface, overlapping, are copied exactly.** They went
  through A8R8G8B8 and back, which rounded their colours; `CopyPlanar` now copies rows in the
  order that keeps the source intact, so these take the plain copy as other planar copies do.
- **The crash log's whole stack and exception handlers are kept when the crash left ESP off
  the thread's stack.** The cutoff at the crash handler's own frames (2.1.2) assumed the
  handler ran on the thread's stack; with ESP elsewhere (a return through a broken stack
  can leave it anywhere) the whole-stack line came out empty and every handler record was
  skipped.
- **An export forwarder is read only within its DLL's export directory.** A forwarder name
  with no end there was read past it.
- **`tools/san_pixels.sh` checks overlapping copies against a reference:** self-blits in
  every direction (mirrored too), and DXT block and YV12/I420 plane copies, each compared
  with the same copy made from a copy of the surface.

## 2.1.2
- **The crash log's whole-stack line no longer shows made-up entries** (such as
  `ddraw.dll+0x8623e610`). It went on into the crash handler's own stack, which changes while
  it is read, and read each value twice; it now stops where the handler's frames begin and
  reads each value once, as the other stack lines now do too. The exception handler chain
  leaves out the handler's own records.

## 2.1.1
- **Faster 16-bit and 32-bit colour fills.** `Surface::FillCore` now fills 16-bit and 32-bit
  rows with SSE2 stores, and all CPU pixel conversion, blitting, and fill paths use
  alignment-safe loads and stores so odd-pitched client surfaces can't trigger misaligned
  word accesses.
- **Alignment-safe PE export reading in `winmm.dll` and `hooks.cpp`.** The loader's `ddraw.dll`
  export check (`IsDd2d9`) and the IAT/export lookup helpers (`ExportTable`, `NamedExport`,
  `OwnExport`, `ImageOf`) now read PE headers and export directory tables via `memcpy`, and
  `IsDd2d9` validates `e_lfanew` before reading `IMAGE_NT_HEADERS32`.
- **Overlapping downward planar YUV copies.** `CopyPlanar` now copies rows bottom-to-top when
  blitting a YV12/I420 surface onto a lower overlapping region of itself, matching `CopyBlocks`.
- **Sanitizer test support.** Added `-Dubsan=true` in Meson for Win32 UBSan builds of
  `ddraw.dll` and `winmm.dll`, and a native Linux ASan + UBSan test harness
  (`tools/san_pixels.sh`) covering format conversion, software blitting, and FourCC codecs.

## 2.1.0
- **New option `modes`: the display sizes a game is offered.** `all` (the default, as
  before): the classic sizes that fit the screen and every size the monitor offers;
  `classic`: the classic ones alone; or a list, `modes=640x480,800x600,1024x768`, given in
  that order whatever the screen's size. For games that can't take a long list or pick a
  size they can't draw at. `SetDisplayMode` takes any size either way.
- **New option `inputdevices`: DirectInput's list of devices as the game is given it**
  (`EnumDevices`, DirectInput 1-8).
  - `all` (the default): the list is kept for 2 seconds and given again when the game asks
    again with the same arguments. Need for Speed: Porsche Unleashed asks over and over
    while it runs, and DirectInput looks at every device each time (under Wine, every HID
    device on the machine): a hitch each time. Here, under Wine, a second call takes 0.009 ms
    in place of 2 to 6; the game's hitching is gone with it on the user's machine. A
    controller plugged in shows up 2 seconds later at most.
  - `controllers`: the same, with only keyboards, mice and game controllers listed: the
    kinds DirectInput calls device, device control, screen pointer, remote and supplemental,
    which a game can take for a joystick, are hidden.
  - `keyboardmouse`: no game controllers either.
  - `off`: DirectInput's own list, asked every time, as before.
- **A 32-bit flip chain `gpu2d` keeps on the GPU reads back with its unused byte clear**, as
  the CPU's blits and fills leave it from sources that have it clear; it came back set. A
  game that compares whole pixels it locks (black as 0) saw none equal.
- **dd2d9's own passes are drawn with dithering off.** A Direct3D game's `DITHERENABLE`
  stayed set for the sprites and fills `gpu2d` draws, the presenter's passes and the copies
  between surfaces, which carry pixels over as they are.
- A colour fill `gpu2d` queues is held as its colour's 32 bits, not as a float (a colour of
  alpha 255 and red below 128 reads as a signalling NaN, which a copy through the x87
  registers changes).
- `gpu2d`'s stretched blits: a Direct3D 9 without R32F textures is asked for them once, not
  at every such blit.
- `ddtest modes` (run with each setting) and `di8mouse list` (DirectInput 7 and 8, made
  directly and through COM, with each setting): the lists a game is given.
- The log's settings lines give `modes` and `inputdevices`.

## 2.0.3
- **A dialog opened from one of the game's dialogs takes the mouse under Wine too.** 2.0.1
  made a dialog owned by the game's window topmost when it came in front (Claw's custom level
  menu); a dialog owned by such a dialog, a few levels down, is now made topmost the same way.
  It doesn't activate or deactivate the game's window, so dd2d9 now also follows the game's
  foreground changes (a WinEvent hook, under Wine only). The 1.5 s timer that keeps the
  game's window topmost does the same check, and makes a dialog topmost again if a window
  manager took that away while it was open (logged once more, "made topmost again").
- **The logs of a game's other copies no longer pile up.** Since 2.0.1 a copy started while
  another runs writes `dd2d9-<process id>.log`; each one written now deletes the older ones
  beside it past the newest four. One still open (its copy running) is left alone, and only
  files named exactly so are touched.
- **The crash log can't fault reading the module list.** When the loader lock can't be taken
  (another thread holds it, or the crashed one does), the list is read as it is; each entry,
  each module's headers and its name are now read only if the memory manager says they can be
  (`VirtualQuery`), so a DLL loading or unloading on another thread at that moment can't make
  dd2d9's handler crash in place of the game. A module's executable sections are kept for up
  to 8 (4 before); one with more has its headers checked the same way before they're read
  again.
- **`drawtrace` gives the fog's values:** start, end, density, colour, and whether table fog's
  depth is taken from z or w (as `FogPastZ` decides), on each traced draw with fog on, for
  untransformed draws through the vertex shader too. High Stakes' night fog needed a debug
  build to show them.
- **Built with llvm-mingw's latest release** (20261202, Clang 23), its `msvcrt` variant, which
  runs on Windows Vista and later as before (the `ucrt` one would need the Universal C Runtime
  there). Its C++ library no longer brings in `std::abs` for `fourcc.cpp` without
  `<cstdlib>`, now included; and Clang's new warning about `virtual` on the methods of a
  `final` class is turned off: it came from the wrapper classes' methods that an older
  interface version doesn't have, which nothing calls through that version.
  The build gives no warnings. The README's build section names the toolchain.

## 2.0.2
- **`mousemerge` works in builds made with Clang (llvm-mingw), as 2.0.1's release is.** The
  hooks on the DirectInput mouse took the property a game sets as a GUID reference and
  looked for DIPROP_BUFFERSIZE (1) at its address; Clang may take a reference's address as
  never 1 (a GUID's address being aligned), so the game's buffer size never reached dd2d9
  and the buffer wasn't made bigger: a 1000 Hz mouse's moves overflowed a small buffer and
  were lost (64 one-pixel moves through a buffer of 16 came to 15). The property is taken
  as the pointer it is. (`ddtest`'s mousemerge checks and the
  `di8mouse` runs failed only in the Clang build.)
- The build gives no warnings with Clang either: two Clang-only warnings, about the COM
  methods' `nothrow` in mingw-w64's headers and about initializers' inner braces, are turned
  off for Clang in `meson.build`; the test tools' two are fixed.

## 2.0.1
- **A dialog of the game's over its fullscreen window takes the mouse under Wine.** Claw's
  custom level menu (CrazyHook's, a modal dialog owned by the game's window) took the
  keyboard but no clicks, under i3 and Openbox, fullscreen and windowed, with Wine's own
  ddraw too: the window manager showed the menu on top, but Wine kept it below the game's
  topmost window in its own stacking and gave every click to the game's window, which the
  dialog had disabled. A dialog owned by the game's window is made topmost while it's in
  front, as Windows places a topmost window's owned windows. The log says when.
- **No fight with the window manager while a dialog of the game's is in front** (under
  Wine). i3 tiled Claw's menu beside the game, or moved the game's window 12 rows up again
  and again while the menu was up, and dd2d9 covered the screen with the game's window each
  time: the menu was hidden and the game's window took the front back, several times a
  second. The window is now left as the window manager puts it while the dialog is in
  front, and covers the screen again once the game's window is back in front. (Since
  1.11.0, which covers the screen again after the window manager shrinks the window.)
- **Table fog in w's units through a projection that says z is taken from w** (a 2.0.0
  regression with `gpups`, and with Wine's own Direct3D 9 before). Need for Speed: High
  Stakes and III draw transformed vertices only, with no projection set (identity, so z), and
  fog the night's distance with EXP table fog of density 0.005: from z, at most 1, that is
  no fog at all, and the far background shone at night. Fog that z can't give, linear fog
  with its start or end past 1 or exponential fog of density under 0.1, is now taken from w,
  whatever the projection: in gpups' shader, and for Direct3D 9's own fog through the stand-in
  projection dd2d9 already gives Direct3D 3-6's draws (Direct3D 7's transformed draws too).
  The log says so, once for each fog mode ("… through a projection that says z: from w"),
  so a game that relies on it shows in its log. New `texops` checks: linear and EXP table fog
  of transformed vertices with no projection.
- **A second copy of a game running at the same time gets a log of its own**,
  `dd2d9-<process id>.log`, beside `dd2d9.log`. A game that starts a new copy of itself
  before the old one exits (Claw with CrazyHook, for a custom level) had both writing over
  each other's lines in one file.
- `ddtest audit borderless`: a dialog in front while the window manager sizes the game's
  window, and while the game's own call moves it (left so, then covering the screen again
  once the game's window is back); a modal dialog owned by the game's window, topmost, the
  window at its middle.

## 2.0.0
- **New option `gpu2d` (on): DirectDraw's own drawing on the GPU.** A Blt or colour fill
  whose target has its newest pixels on the GPU is drawn there, instead of the whole target
  read back, drawn on the CPU and sent up again:
  - a render target Direct3D drew into: sprites, cursors and HUDs over a 3D frame
    (`ddbench hud`, 50 colour-keyed sprites a frame over a Direct3D frame: 107 to 2034 fps
    under wined3d on a software GPU);
  - a flip chain's buffers in exclusive mode, kept on the GPU from their first such Blt and
    presented from there. A buffer the CPU reads back 8 times (Lock, GetDC) is drawn on the
    CPU from then on. On the user's machine (DXVK on RADV), `gpu2d` off and on: wrapbench's
    2d-fill 3,791 to 10,728 fps, 2d-sprites 1,559 to 3,528; 2d-lock, 2d-gdi and 2d-8bit,
    which lock or get a DC every frame, as before. (Not offscreen surfaces: a windowed
    frame composed on the GPU and copied to the primary there ran 2d-window at a steady
    85 fps instead of 2,900.)
  Copies and source colour keys (the key made alpha 0, tested away) are queued and drawn
  together when anything else uses the device; colour fills likewise, as quads of the colour.
  Stretched and mirrored blits onto a render target Direct3D drew into take each pixel from
  the source pixel the CPU blitter picks (XP's rule): its column and row maps are sent as
  textures the pixel shader reads through. (Into a flip chain kept on the GPU they stay on
  the CPU: the lookups cost the user's integrated GPU more than the CPU's blit, 2d-stretch
  2,550 to 1,390 fps.) Destination keys, other ROPs, palettized and FourCC surfaces stay on
  the CPU.
- `ddtest gpu2d`, run with `gpu2d` on and off: plain and keyed BltFast, a keyed Blt through a
  clipper, a source changed between blits, colour fills, a Direct3D draw after them (on top),
  stretched, shrunk and mirrored blits compared pixel for pixel with the CPU's, a flip chain
  in 16 and 32 bits read back after two frames and again after a third, a windowed frame
  composed offscreen and blitted to the primary (on the CPU).
- The log's settings lines list the GPU options (`gpumesh` to `gpu2d`) as they were read.
- `ddbench hud`: a Direct3D frame with 0, 50 and 500 colour-keyed sprites blitted over it.
- **New option `gpups` (on): the fixed pixel pipeline as pixel shaders dd2d9 makes.** The
  texture stages (every Direct3D 7 op and argument modifier, TFACTOR, bump mapping), the
  specular colour and table fog are made into a ps_2_0 shader for each combination the
  game uses, assembled at runtime as tokens (no shader compiler: Wine's can't build these
  for ps_2_0, and Windows' may be missing), cached, and only looked at again when a state
  it reads changes. The rules Direct3D's fixed pipeline has are kept: each stage clamped, an
  op reading the texture of a stage without one is SELECTARG1 CURRENT, DOTPRODUCT3 fills
  the alpha, the specular colour added unclamped before fog. Past ps_2_0's limits (more than
  five stages with textures, or two linearly filtered 8-bit textures in one draw), the
  fixed pipeline as before (the 8-bit textures converted). Nor with the fixed pipeline's own
  vertex fog: wined3d with a pixel shader bound drew that fog wrongly (Wine's
  `test_negative_fixedfunction_fog`, EXP vertex fog; a `texops` check).
- **Table fog from each pixel's own depth, the same on every Direct3D 9** (`gpups`). The
  vertex shaders (lighting, transformed vertices) give the pixel shader the clip-space z and
  w; z / w is the screen's depth interpolated as the rasterizer's, w is w, as the projection
  decides (1.12.2's rule). Direct3D 9's own table fog differed: Wine's takes z for
  transformed vertices whatever the projection, DXVK 2 drew none for them, DXVK 3 takes w
  for every draw (no fog through an orthographic projection, which `ddtest mesh`'s check
  showed on DXVK 3.2: it passes now). Direct3D 7 draws with table fog go through the
  lighting shader for it (its lighting Lighter's, within one step of D3D9's).
- **8-bit textures looked up from their palette in the shader** (`gpups`): a texture of one
  level is sent as its indices (L8) and its palette's 256 texels (each entry as the CPU's
  conversion makes it, colour key and palette alpha included), so a palette change sends
  1 KB instead of the whole texture converted. Linear filtering is done by the shader from
  the four nearest texels (as the converted texture filtered by the GPU). Mipmapped ones are
  converted as before.
- **The lighting shader skips the spot cone without a spot light** (a quarter of each
  light's instructions in a point light's draw), and fog with its start equal to its end is
  a constant instead of a branch (the boolean it took is the spot one now).
- `ddtest texops`, run with `gpups` on and off: each op, the modifiers, two stages, the
  specular add, a stage without a texture, a blend by the texture's alpha with no TEXTURE
  argument, bump mapping, an 8-bit texture point and linear, EXP vertex fog, Direct3D 7
  table fog through a perspective and an orthographic projection. Expected values dd2d9's
  own (Direct3D's formulas worked through), not XP measurements.

Versions before 2.0.0: [`docs/CHANGELOG-1.x.md`](docs/CHANGELOG-1.x.md).
