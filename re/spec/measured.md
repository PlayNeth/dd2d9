# What the machines answered (`fmtprobe`'s sections 45 to 75)

Asked for 2.5.3 of three machines: **XP** SP3 (in VirtualBox; its RGB, MMX and Ramp devices), **98** with a Voodoo3 (in 86Box; DirectX 8.1's
`ddraw.dll`; its RGB device and the Voodoo3's HAL) and **11**, Windows 11's own `ddraw.dll` on an Intel UHD (its RGB device and HAL).
"Windows" is all of them. What agreed with dd2d9 isn't listed. *Done* is as Windows does since 2.5.3; *kept* is a difference
left on purpose, with why. What each section asks is at its head in `tests/fmtprobe_*.cpp`; the tests that hold the answers are in
`tests/ddtest_asked.cpp`.

## Pixels: shading, depth, patterns (45 to 47)

| Windows | dd2d9 |
| --- | --- |
| Gouraud colours run straight across the screen, not by `rhw`, on XP's and 98's RGB device and the Voodoo3; by perspective on 11's HAL. | Kept: by perspective. Direct3D 9 has nothing else. |
| `TEXTUREPERSPECTIVE` off: texels run straight across on the RGB devices, by perspective on the HALs. | Kept: by perspective, a HAL's way. |
| `ZBIAS`: on the Voodoo3 a unit is 2 steps of a 16-bit Z buffer (it passes over a depth up to 2b + 1 steps nearer). The RGB devices ignore it. 11's HAL pushes the surface away. | Kept: 5e-6 a unit towards the viewer (0.33 of a 16-bit step), Wine's figure, which decals in games were tried with. |
| `LINEPATTERN` is drawn by the RGB devices only. `LASTPIXEL` changes nothing anywhere. | Neither, as the HALs. |
| `ALPHAREF` past 255: the RGB devices compare the whole DWORD, the Voodoo3 its low byte. | The low byte. |
| What a draw wrote to the stencil alone isn't in a later `Lock` of the Z buffer on 11's HAL. | The same: Direct3D 9 gives the depth back and not the stencil. |

## Textures (48 to 53, 58)

| Windows | dd2d9 |
| --- | --- |
| Colour keys through Direct3D 7: neither the Voodoo3 nor 11's HAL applies one; the RGB devices do. With `LINEAR` the texels beside a keyed one show its colour as a halo. | Kept: applied on every device, as XP-era drivers with the cap did; keyed texels count as black and clear in the filter. |
| 1-, 2- and 4-bit texels are read from the byte's low bits up: `21` is entry 1, then 2. | *Done* (was from the high bits down). |
| A palettized texture without a palette: transparent black on the RGB devices; the Voodoo3 refuses the draw (`DDERR_NOPALETTEATTACHED`). | Kept: greys. |
| `SetLOD` on the HALs: no level larger than it is drawn, minified or not, as with `MAXMIPLEVEL`. The RGB devices ignore it. | *Done.* |
| The RGB devices go to the next level half a level later. | Kept: as the HALs. |
| `PROJECTED`: untransformed vertices are divided by the coordinate the count names (`COUNT3`: the 3rd, `COUNT4`: the 4th), a coordinate missing being 0, but the first after the vertices' own, which is 1. Transformed ones by their own last (of 3 the 3rd, of 4 the 4th; of 2 not at all), whatever the count. | *Done* (was one coordinate before). |
| `COUNT1`: the first coordinate goes through the matrix, the second is 0. | *Done* (the matrix was left out). |
| `WRAP0`, `WRAPU`, `WRAPV`: the shorter way round the texture between two vertices, on XP, 98 and the Voodoo3; 11's HAL doesn't. | *Done*, on the CPU (`gpuwrap.cpp`): Wine's Direct3D 9 has no such state. |
| `D3DTFG_FLATCUBIC` and `GAUSSIANCUBIC` on 11's HAL: a point filter. | Kept: linear, nearer to what was asked for. |
| `CAMERASPACEREFLECTIONVECTOR` with `LOCALVIEWER` off: the normal. | *Done* (Wine's Direct3D 9 reflected all the same). |
| `PREMODULATE`: the stage's result times the next stage's texel, then the next stage goes on from there. | *Done.* |
| `Load` and copies between two formats: `E_NOTIMPL`. | Kept: converted. No game can depend on the refusal, and some were written on drivers that did convert. |

## Lights, fog, clipping (54, 55, 60, 73, 74)

| Windows | dd2d9 |
| --- | --- |
| A material of power 0 (also a power of 0 after another): the highlight is that of the last power above 0; none if there was none. | *Done* (was a highlight of full strength everywhere); not on the T&L HAL, which gives its card 0. |
| The highlight with `LOCALVIEWER` off is worked out when a light is set and kept when only the state changes (55 has none; 73, with the light set after, has it). | Kept: always worked out from what is set. |
| A spot light's falloff: the factor is held to 1 inside the inner cone; between the cones ((cos α − cos φ/2) / (cos θ/2 − cos φ/2)) to the power of the falloff. | *Done*: such lights are dd2d9's own; Intel's Direct3D 9 let the factor pass 1. |
| All three attenuations 0: the light adds nothing (its vertices are black). | Kept: full strength, as Direct3D 9 does; the documentation forbids it. |
| Range fog: each vertex's factor is held to 0 to 1 before it is spread over the triangle. | Direct3D 9 does it the same; it differs only on triangles the far plane cuts. Kept. |
| Fog from the light states (Direct3D 2 and 3): **linear between `FOGSTART` and `FOGEND`, whatever the mode is**; none before the start; full from the end on. So with an end before the start there is none before the start, and with both alike a step. | *Done* (was `EXP` and `EXP2` for those). |
| Direct3D 1 (every device) and Direct3D 2's HAL: any mode fogs everything wholly. | Kept: linear, as Direct3D 2's RGB device: a game made for these had its fog from a driver of its time. |
| Direct3D 1 and 2, `FOGENABLE` with no mode: a lit `D3DVERTEX` isn't fogged; a `D3DLVERTEX` by its specular's alpha. Direct3D 3: both by the specular's alpha, which is 0 (all fog) for lit ones. | *Done* for 1 and 2. |
| User clip planes in the clip status: a bit for each plane *enabled*, counted from 0x40 in their order (plane 5 alone: 0x40), and the extents are of what the planes leave. | *Done* (was the plane's own number, and the extents before the cut). |
| With `CLIPPING` off, the HALs without T&L draw untransformed vertices nearer than the near plane or past the far one. | Kept: clipped by depth. |
| `rhw` of −1: the RGB devices draw nothing. | Kept: drawn, as the HALs. |
| Table fog `EXP` of transformed vertices: by the depth on 11's HAL. | Kept: by W, as the drivers with `WFOG` did. |

## Vertex buffers, calls (56, 57, 69, 75)

| Windows | dd2d9 |
| --- | --- |
| `ProcessVertices` with `LIGHT` where no highlight is made: the vertex's own specular passes, colour and alpha. | *Done* (was its alpha only). |
| `ProcessVertices` with `CLIP`: a vertex past a side but within the guard band is projected as one inside; past the near or far plane it stays in clip space. | *Done* (every one outside stayed in clip space). |
| `ProcessVertices` from transformed vertices takes them for untransformed, by the same layout. | The same. |
| `ProcessVertices` with `CLIP` into a buffer made `DONOTCLIP`; drawing with clip plane 32 set; the texture handle 0x7777: Windows crashes. | Kept: ignored or refused. |
| `GetInfo` on a HAL: `S_FALSE` for every id, on 11. (98: `S_OK` for 0, 4 and 5; the RGB devices `E_FAIL` for them.) | *Done*: a HAL as on 11. |

## Direct3D 1 (61, 62, 70 to 72)

| Windows | dd2d9 |
| --- | --- |
| `Clear` of the Z buffer with a background depth surface copies that surface into it, on the RGB devices; the HALs clear to 1. | *Done.* |
| `D3DOP_SPAN` draws nothing, clipped or not. | *Done* (drew points). |
| The edge flags of a wireframe triangle: honoured by the RGB devices only. | As the HALs. |
| Execute buffers of 4100 vertices draw; of 8000 crash. | Kept: drawn. |
| A light of type 5 or 0: `SetLight` is `DDERR_INVALIDPARAMS`; the vertices lit by it are black. Type 4 (`PARALLELPOINT`) lights. | The same. |
| A device outliving its DirectDraw object: its calls still work on XP; 98 and 11 crash when the surface goes. | Kept: still work. |

## Surfaces, copies, the rest (63 to 68)

| Windows | dd2d9 |
| --- | --- |
| `CreateSurface`: `DDSCAPS_VIDEOPORT` is made. Execute buffer (0x800000) alone: in system memory. `DDSCAPS2_MIPMAPSUBLEVEL` is taken off. `dwCaps2` 0x08000000: `DDERR_INVALIDPARAMS`. A texture of an unknown FOURCC in video memory: `DDERR_UNSUPPORTEDFORMAT`. | *Done.* |
| A plain surface of DXT blocks: refused. | Kept: made; harmless. |
| `Blt` between two formats: `E_NOTIMPL`. `DDBLT_KEYDESTOVERRIDE`: `DDERR_NOCOLORKEYHW`. | Kept: both done; drivers of the time did them. |
| `DDBLT_ROP` with `dwROP` 0 (`BLACKNESS` is 0x42): `DD_OK`, and the surface filled with `ffffffff`. | Kept: `DDERR_NORASTEROPHW`. |
| `IDirectDrawSurface::ReleaseDC` with a `Lock` made after the `GetDC` ends that lock too; its `Unlock` is then `DDERR_NOTLOCKED`. | Kept: the lock stays, so nothing written after is missed. |
| A window's clipper on an offscreen surface: its visible part at the *screen's* coordinates. | Kept: surface-blt.md, difference 14. |
| Two rectangles of a system-memory texture can't be locked at once. A lock past the edge is taken. | The same. |
| `DirectDrawEnumerateA`'s callback returning 0 ends the list. | The same. |
| `EnumSurfaces` needs `DOESEXIST` or `CANBECREATED` with one of `ALL`, `MATCH`, `NOMATCH` that fits: otherwise `DDERR_INVALIDPARAMS`. | The same. |
| Every gamma ramp is taken: black, white, twice as bright, upside down. | The same. |
| A game brought back from the taskbar gets `WM_SYSCOMMAND(SC_RESTORE)`, `WM_QUERYOPEN`, then the size of its own mode; `TestCooperativeLevel` and the surfaces as window-procedure.md says. | The same; the messages while it is minimized come in a slightly different order, as dd2d9 minimizes it itself. |
