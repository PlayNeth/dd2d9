# What was read or worked out and not measured

Everything of the other files here that was open as of 2.5.2 ("Not determined", "uncertain"), every state, flag and call of the
interfaces' headers, and every value dd2d9's tests had only from itself was asked of Windows by `fmtprobe`'s sections 45 to
75. The answers are in [measured.md](measured.md). This is what stays open.

## Asked and not answered

| What | Why |
| --- | --- |
| **Bump maps**, with luminance; cube maps (section 52) on a card of the time | XP's RGB device and the Voodoo3 have neither; Windows 11's Intel driver agrees with dd2d9. |
| The caps of an emulation-only object in full, its primary's gamma (section 63) | None was made there on any machine, beside an ordinary object in use; section 11 had one made on XP. dd2d9 makes it. |
| The calls Windows crashes on (measured.md: `CLIP` into a `DONOTCLIP` buffer, clip plane 32, the handle 0x7777, execute buffers of 8000 vertices) | There is no answer to match. |

## Not asked

| What | Why |
| --- | --- |
| Which application-compatibility entries set `dwAppHackFlags`; what coop bit 0x2000 is and who sets it | Inside Windows; no call shows it. |
| The meaning of private fields (`lpSurfMore+0x70`, the GBL's monitor fields, the DDHAL callbacks' offsets), the FPU save sites, allocators' zeroing | The same. |
| Return values after an exception where the code returns an uninitialised local | Whatever was in memory. |
| HAL devices on drivers older than DirectX 6's; drivers that write the render-state array; palette callbacks of a driver | No such driver at hand; dd2d9 has its own. |
| Several monitors (`GetClipList`'s and `WM_DISPLAYCHANGE`'s branches) | The machines have one. |
| `WM_POWER` from the system | Nothing sends it on NT; the rule for it is tested by sending one. |
| What a call through a real vtable does after `QueryInterface` on an object never initialised | Reads a null pointer; no game does. |
| `IDirect3DTexture::Initialize`, the reference rasterizer | The first does nothing after a texture is made; the last isn't part of Windows. |
| A gamma ramp converted on the CPU after the GPU's conversion failed on that frame | dd2d9's own; it would take a GPU that fails on demand. |
