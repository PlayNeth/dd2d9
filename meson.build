project('dd2d9', 'cpp',
  version : '2.5.3',
  default_options : ['cpp_std=c++17', 'warning_level=2', 'buildtype=release', 'b_ndebug=if-release'])

cpp = meson.get_compiler('cpp')
if host_machine.system() != 'windows' or host_machine.cpu_family() != 'x86'
  error('DD2D9 targets 32-bit Windows; use --cross-file build-win32.txt')
endif

# -ffp-contract=off: no fused multiply-adds, even where -march allows them (the vertex
# pipeline's four-lane code gives exactly the scalar code's answers, operation by operation).
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-msse2', '-mfpmath=sse',
                      '-ffp-contract=off', language : 'cpp')
# Clang (llvm-mingw) only: mingw-w64's headers declare the COM methods nothrow, which the
# implementations don't repeat, and aggregate initializers here leave out inner braces. Both
# are as GCC takes them; neither changes the code. Clang 21 on (-Wextra): the wrappers'
# template gives every interface version every method, and the ones an older interface lacks
# are virtual (STDMETHOD) in a final class without overriding anything, never called through it.
if cpp.get_id() == 'clang'
  add_project_arguments('-Wno-missing-exception-spec', '-Wno-missing-braces', language : 'cpp')
  add_project_arguments(cpp.get_supported_arguments('-Wno-unnecessary-virtual-specifier'), language : 'cpp')
endif
# The version the log's first line gives: the project's, above. And its name, for shared/.
add_project_arguments('-DDD2D9_VERSION="' + meson.project_version() + '"',
  '-DSHARED_NAME="' + meson.project_name() + '"', language : 'cpp')

win_deps = []
foreach lib : ['d3d9', 'dxguid', 'uuid', 'gdi32', 'user32', 'ole32', 'winmm']
  win_deps += cpp.find_library(lib)
endforeach

static_link = ['-static', '-static-libgcc', '-static-libstdc++']
ubsan_on = get_option('ubsan')
ubsan_args = ubsan_on ? ['-g', '-fno-omit-frame-pointer', '-fsanitize=undefined', '-fno-sanitize-recover=all'] : []
strip_arg = ubsan_on ? [] : ['-s']

ddraw = shared_library('ddraw',
  'src/main.cpp', 'src/attach.cpp', 'src/blit.cpp', 'src/blitcore.cpp', 'src/blitfourcc.cpp',
    'src/buffer.cpp', 'src/clipper.cpp', 'src/compat.cpp', 'src/compatdisplay.cpp', 'src/compatgdi.cpp',
    'src/compatsys.cpp', 'src/config.cpp', 'src/convert.cpp', 'src/d3d6dev.cpp', 'src/d3d6draw.cpp',
    'src/d3d6drv.cpp', 'src/d3d6exec.cpp', 'src/d3d6obj.cpp', 'src/d3d6vp.cpp', 'src/d3d6xform.cpp',
    'src/d3d7draw.cpp', 'src/d3d7obj.cpp', 'src/d3d7pipe.cpp', 'src/d3d7sb.cpp', 'src/d3d7state.cpp',
    'src/d3dxlate.cpp', 'src/ddcaps.cpp', 'src/ddcreate.cpp', 'src/ddgdi.cpp', 'src/ddhook.cpp', 'src/gdiscreen.cpp',
    'src/ddmode.cpp', 'src/ddraw.cpp', 'src/ddscreen.cpp', 'src/ddtiming.cpp', 'src/ddvideoport.cpp', 'src/ddwindowed.cpp',
    'src/ddwindow.cpp', 'src/format.cpp', 'src/fourcc.cpp', 'src/gpu.cpp', 'src/gpu2d.cpp', 'src/gpucontext.cpp',
    'src/gpuwrap.cpp',
    'src/gpudepth.cpp', 'src/gpudraw.cpp', 'src/gpulit.cpp', 'src/gpulitx.cpp', 'src/gpups.cpp', 'src/gpupsctx.cpp', 'src/gpuformat.cpp', 'src/gpukept.cpp', 'src/gpusurf.cpp', 'src/gputex.cpp',
    'src/dinputmouse.cpp', 'src/hooks.cpp', 'src/input.cpp', 'src/inputpaint.cpp', 'src/lock.cpp', 'src/log.cpp',
    'src/overlay.cpp', 'src/overlaygpu.cpp', 'src/palette.cpp', 'src/presentconv.cpp', 'src/presenter.cpp', 'src/presentpass.cpp',
    'src/quadpass.cpp', 'src/surface.cpp', 'src/util.cpp', 'src/video.cpp',
  # (The same in gl2d9: shared/README.md.)
  'shared/clock.cpp', 'shared/crashlog.cpp', 'shared/dpi.cpp', 'shared/logfile.cpp', 'shared/settings.cpp',
    'shared/system.cpp', 'shared/threads.cpp',
  name_prefix : '',
  vs_module_defs : 'src/ddraw.def',
  dependencies : win_deps,
  cpp_args : ubsan_args,
  link_args : static_link + ubsan_args + ['-Wl,--enable-stdcall-fixup'] + strip_arg,
  install : true)

# dd2d9's loader: a winmm.dll for the folder of a game that loads no ddraw.dll (a GDI game going
# fullscreen with ChangeDisplaySettings), passing every call on and loading dd2d9 beside it.
shared_library('winmm', 'loader/winmm.cpp', 'loader/stubs.cpp',
  name_prefix : '',
  vs_module_defs : 'loader/winmm.def',
  cpp_args : ubsan_args,
  link_args : static_link + ubsan_args + strip_arg,
  install : true)

# Test program; links against the system ddraw.dll import library, so it runs
# with whichever ddraw.dll sits next to it.
executable('ddtest', 'tests/ddtest.cpp', 'tests/ddtest_unit.cpp', 'tests/ddtest_screen.cpp', 'tests/ddtest_d3d.cpp', 'tests/ddtest_mesh.cpp', 'tests/ddtest_texops.cpp', 'tests/ddtest_gpu2d.cpp', 'tests/ddtest_modes.cpp', 'tests/ddtest_scale.cpp',
  'tests/ddtest_surfaces.cpp', 'tests/ddtest_fuzz.cpp', 'tests/ddtest_mouse.cpp', 'tests/ddtest_overlay.cpp',
  'tests/ddtest_window.cpp', 'tests/ddtest_measured.cpp', 'tests/ddtest_drawn.cpp', 'tests/ddtest_asked.cpp',
  'tests/ddtest_input8.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32'), cpp.find_library('winmm'), cpp.find_library('vfw32'),
                  cpp.find_library('dinput'), cpp.find_library('dinput8')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)
# ddtest's stand-in for a Windows module calling a dd2d9 hook (copied into the Windows folder).
shared_library('wincaller', 'tests/wincaller.cpp',
  name_prefix : '',
  link_args : static_link + ['-Wl,--kill-at'],
  install : false)

# di8mouse: a mouse read through DirectInput 8 (or 7) once a frame, as a game reads it, for
# mousemerge: by hand with a real mouse, or "di8mouse auto" (see its first lines).
executable('di8mouse', 'tests/di8mouse.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dinput8'), cpp.find_library('dinput'),
                  cpp.find_library('dxguid'), cpp.find_library('winmm'), cpp.find_library('ole32'),
                  cpp.find_library('user32'), cpp.find_library('gdi32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# GDI fullscreen test: a GDI game going fullscreen with ChangeDisplaySettings, dd2d9 brought in by
# the loader (run beside winmm.dll and ddraw.dll; see the file).
executable('gditest', 'tests/gditest.cpp',
  dependencies : [cpp.find_library('gdi32'), cpp.find_library('user32'), cpp.find_library('winmm')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# Performance benchmark (blitter throughput, flip loop, windowed updates).
executable('ddbench', 'tests/ddbench.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# Reload test: the DLL freed and loaded again while the window stays subclassed.
executable('reloadtest', 'tests/reloadtest.cpp',
  dependencies : [cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# Focus test: an exclusive-mode flip chain switched away from and back ("paintfg" arg).
executable('focustest', 'tests/focustest.cpp',
  dependencies : [cpp.find_library('user32'), cpp.find_library('ddraw')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# Direct3D 7 test: a triangle through dd2d9's Direct3D 7, 2D on top, flipped ("3d", "gamma" args).
executable('d3d7test', 'tests/d3d7test.cpp', 'tests/d3d7test_texture.cpp', 'tests/d3d7test_vertex.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# What a ddraw.dll and its driver answer (see the comments of fmtprobe.cpp and fmtprobe2.cpp). Built
# without SSE (the project's -msse2 undone): it is run on machines of the time, a Pentium II
# among them, where dd2d9 itself doesn't run. (Marked for Windows 4.0: XP and 98 don't start a program
# marked for a later one, as the linker's own 6.0 is. With Windows' own printf, and without
# exceptions: the toolchain's printf and what throws and catches are built with SSE2.)
old_cpu = ['-fno-exceptions', '-march=pentium', '-mno-sse2', '-mno-sse', '-mno-mmx', '-mfpmath=387', '-D__USE_MINGW_ANSI_STDIO=0']
old_windows = ['-Wl,--major-os-version=4', '-Wl,--minor-os-version=0', '-Wl,--major-subsystem-version=4',
               '-Wl,--minor-subsystem-version=0']
executable('fmtprobe', 'tests/fmtprobe.cpp', 'tests/fmtprobe2.cpp', 'tests/fmtprobe_exclusive.cpp',
  'tests/fmtprobe_tries.cpp', 'tests/fmtprobe_surfaces.cpp', 'tests/fmtprobe_screen.cpp',
  'tests/fmtprobe_drawing.cpp', 'tests/fmtprobe_raster.cpp', 'tests/fmtprobe_textures.cpp',
  'tests/fmtprobe_vertices.cpp', 'tests/fmtprobe_old3d.cpp', 'tests/fmtprobe_execute.cpp',
  'tests/fmtprobe_more.cpp', 'tests/old_cpu.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('advapi32')],
  cpp_args : old_cpu,
  link_args : static_link + old_windows,
  win_subsystem : 'windows,4.0',
  install : false)
# fmtprobe's gamma calibrator (tests/fmtcal.cpp), put beside it.
shared_library('fmtcal', 'tests/fmtcal.cpp', 'tests/old_cpu.cpp',
  name_prefix : '',
  cpp_args : old_cpu,
  link_args : static_link + ['-Wl,--kill-at'] + old_windows,
  install : false)

# A DLL that reads the machine's memory (tests/hooktool.cpp), for ddtest's check of the
# modules dd2d9's hooks reach.
shared_library('hooktool', 'tests/hooktool.cpp',
  name_prefix : '',
  link_args : static_link + ['-Wl,--kill-at'],
  install : false)

# losstest: lost Direct3D 9 devices (with dfshim.dll), a game's threads at DirectDraw at once,
# and cpus= (see its first lines).
executable('losstest', 'tests/losstest.cpp', 'tests/losstest_soak.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# statetest: state that outlives what set it, or is dropped too soon (see its first lines).
executable('statetest', 'tests/statetest.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# logtest: crashes on purpose, and what the log says of them (shared/).
executable('logtest', 'tests/logtest.cpp', link_args : static_link, win_subsystem : 'windows', install : false)

# A Direct3D 9 with DF24 and DF16 but no INTZ (tests/dfshim.cpp), for dd2d9's Z buffers there.
shared_library('dfshim', 'tests/dfshim.cpp',
  name_prefix : '',
  link_args : static_link + ['-Wl,--kill-at'],
  install : false)

# Shim test: dd2d9 under a stand-in for Windows' compatibility shims (fakeshim.dll hooks
# ddraw.dll's GetProcAddress import as it loads, before it starts, as the shim engine does).
fakeshim = shared_library('fakeshim', 'tests/fakeshim.cpp',
  name_prefix : '',
  link_args : static_link,
  install : false)
executable('shimtest', 'tests/shimtest.cpp',
  link_with : fakeshim,
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# Direct3D 3-6 check and benchmark: ProcessVertices, DrawIndexedPrimitive and execute buffers,
# hashed and timed (two builds compared by their hashes).
executable('d3dimbench', 'tests/d3dimbench.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# dx9mix: a Direct3D 9 game that also uses DirectDraw.
executable('dx9mix', 'tests/dx9mix.cpp',
  dependencies : [cpp.find_library('ddraw'), cpp.find_library('dxguid'), cpp.find_library('d3d9'), cpp.find_library('gdi32'),
                  cpp.find_library('user32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# locktest: the turns threads take at dd2d9's locks (src/util.cpp).
executable('locktest', 'tests/locktest.cpp', 'src/util.cpp', 'shared/clock.cpp', 'shared/logfile.cpp', 'shared/system.cpp',
  'shared/threads.cpp', 'shared/settings.cpp', 'shared/crashlog.cpp', 'shared/dpi.cpp',
  include_directories : include_directories('src', 'shared'),
  dependencies : [cpp.find_library('user32'), cpp.find_library('gdi32')],
  link_args : static_link,
  win_subsystem : 'windows',
  install : false)

# wintests: runs tools/runtests.sh's runs on Windows itself.
executable('wintests', 'tests/wintests.cpp', link_args : static_link, install : false)

# ddtrace: a separate logging ddraw.dll for developers (tools/ddtrace/README.md).
subdir('tools/ddtrace')
