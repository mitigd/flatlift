project('flatlift', 'c', 'cpp',
  version: '0.1.0',
  default_options: [
    'c_std=c11',
    'cpp_std=c++20',
    'warning_level=2',
    'optimization=2',
  ],
)

capstone_dep = dependency('capstone')
unicorn_dep = dependency('unicorn', required: false)
sdl3_dep = dependency('sdl3', version: '>=3.2.12')
vulkan_dep = dependency('vulkan')
sdl3_ttf_dep = dependency('sdl3-ttf', version: '>=3.2')
freetype_dep = dependency('freetype2')
dl_dep = meson.get_compiler('cpp').find_library('dl', required: false)
m_dep = meson.get_compiler('c').find_library('m', required: false)
threads_dep = dependency('threads')
is_windows = host_machine.system() == 'windows'
# Windows host calls live in one file that never sees guest Win32 headers.
host_platform_src = is_windows ? files('runtime/host/host_win32.c') : []
host_platform_libs = is_windows ? ['-lbcrypt', '-lpsapi'] : []
if is_windows
  # MinGW: expose localtime_r/gmtime_r and friends.
  add_project_arguments('-D_POSIX_THREAD_SAFE_FUNCTIONS', '-D_USE_MATH_DEFINES', language: ['c', 'cpp'])
  add_project_arguments('-include', meson.current_source_dir() / 'runtime/host/win_posix.h', language: 'c')
endif

# Core static recompiler CLI: ELF32 -> C11
flatlift_cli = executable('flatlift',
  'src/main.cpp',
  'src/elf32.cpp',
  'src/pe32.cpp',
  'src/analyze.cpp',
  'src/lift.cpp',
  'src/x87_track.cpp',
  'src/overrides.cpp',
  'src/host_apis.cpp',
  dependencies: [capstone_dep],
  cpp_args: ['-DFLATLIFT_RUNTIME_DIR="' + meson.current_source_dir() / 'runtime' + '"'],
  link_args: is_windows ? ['-static'] : [], # a self-contained flatlift.exe
)

# Portable C11 guest runtime + Linux ELF host library
callback_test = executable('test-immediate-callback',
  'tests/immediate_callback.cpp', 'src/analyze.cpp',
  include_directories: include_directories('src'),
  dependencies: [capstone_dep],
  cpp_args: ['-UNDEBUG'],
)
test('immediate-callback', callback_test)

inline_dispatch_test = executable('test-inline-dispatch',
  'tests/inline_dispatch.cpp', 'src/analyze.cpp',
  include_directories: include_directories('src'),
  dependencies: [capstone_dep],
  cpp_args: ['-UNDEBUG'],
)
test('inline-dispatch', inline_dispatch_test)

nt_boundary_test = executable('test-nt-boundary',
  'tests/nt_boundary.c', 'runtime/ntdll/critical.c', 'runtime/ntdll/object.c', 'runtime/ntdll/mem.c',
  'runtime/ntdll/file.c', 'runtime/win32/kernel32/file.c',
  'runtime/win32/kernel32/path.c',
  'runtime/ntdll/sysinfo.c',
  'runtime/ntdll/security.cpp',
  'runtime/ntdll/image.c',
  'runtime/ntdll/directory.c',
  'runtime/ntdll/sync.c',
  'runtime/ntdll/reg.c',
  'runtime/ntdll/cdrom/drive.cpp',
  'runtime/ntdll/cdrom/IsoReader.cpp',
  host_platform_src,
  link_args: host_platform_libs,
  include_directories: include_directories('runtime'),
  dependencies: [threads_dep],
  c_args: ['-UNDEBUG'],
)
test('nt-boundary', nt_boundary_test)

cryptoapi_test = executable('test-cryptoapi',
  'tests/cryptoapi.c', 'runtime/win32/advapi32/crypt.cpp',
  host_platform_src,
  link_args: host_platform_libs,
  include_directories: include_directories('runtime'),
  dependencies: [dl_dep, threads_dep],
  c_args: ['-UNDEBUG'],
)
test('cryptoapi', cryptoapi_test)

cdrom_test = executable('test-cdrom',
  'tests/cdrom.c', 'runtime/ntdll/object.c', 'runtime/ntdll/file.c',
  'runtime/ntdll/directory.c', 'runtime/ntdll/reg.c', 'runtime/ntdll/sync.c',
  'runtime/ntdll/security.cpp',
  'runtime/win32/kernel32/file.c', 'runtime/win32/kernel32/path.c',
  'runtime/ntdll/cdrom/drive.cpp', 'runtime/ntdll/cdrom/IsoReader.cpp',
  host_platform_src,
  link_args: host_platform_libs,
  include_directories: include_directories('runtime'),
  dependencies: [threads_dep],
  c_args: ['-UNDEBUG'],
)
test('cdrom', cdrom_test)

portable_rt = static_library('flatlift_rt',
  'runtime/dispatch.c',
  'runtime/linux_host.c',
  include_directories: include_directories('runtime'),
  dependencies: [m_dep],
)
python = import('python').find_installation('python3')
test('longjmp', python,
  args: [files('tests/longjmp.py'), meson.current_build_dir()],
  depends: [flatlift_cli, portable_rt],
)
test('spin-loop', python,
  args: [files('tests/spin_loop.py'), meson.current_build_dir()],
  depends: [flatlift_cli, portable_rt],
)
test('x87-track', python,
  args: [files('tests/x87_track.py'), meson.current_build_dir()],
  depends: [flatlift_cli],
)

# Shared native enhancement menu (no game or guest runtime dependencies).
menu_font = custom_target('menu-font',
  input: 'runtime/menu/assets/DejaVuSans.ttf', output: 'menu_font.cpp',
  command: [python, files('runtime/menu/embed_font.py'), '@INPUT@', '@OUTPUT@'],
)
menu_rt = static_library('flatlift_menu',
  'runtime/menu/Menu.cpp', 'runtime/menu/VulkanMenu.cpp', menu_font,
  dependencies: [sdl3_dep, sdl3_ttf_dep, vulkan_dep, threads_dep],
  cpp_args: ['-Wno-missing-field-initializers'],
)
menu_test = executable('test-enhancement-menu', 'tests/enhancement_menu.cpp',
  include_directories: include_directories('runtime'),
  link_with: menu_rt,
  dependencies: [sdl3_dep, sdl3_ttf_dep, vulkan_dep, threads_dep],
  cpp_args: ['-UNDEBUG'],
)
test('enhancement-menu', menu_test, env: ['SDL_VIDEODRIVER=dummy', 'SDL_AUDIODRIVER=dummy'])

# API-neutral presentation, reusable by any native Vulkan graphics backend.
native_present = static_library('flatlift_presentation',
  'runtime/presentation/VulkanPresenter.cpp',
  'runtime/presentation/postprocess/ColorGrade.cpp',
  include_directories: include_directories('runtime'),
  dependencies: [sdl3_dep, vulkan_dep, threads_dep],
  link_whole: menu_rt,
)
mapping_test = executable('test-presentation-mapping', 'tests/presentation_mapping.cpp',
  include_directories: include_directories('runtime'),
  link_with: native_present,
  dependencies: [sdl3_dep, sdl3_ttf_dep, vulkan_dep, threads_dep],
  cpp_args: ['-UNDEBUG'],
)
test('presentation-mapping', mapping_test)

# Vulkan DirectDraw/Direct3D devices.
ddraw_vk = static_library('flatlift_ddraw_vk',
  'runtime/win32/ddraw/vulkan/VulkanBridge.cpp',
  'runtime/win32/ddraw/d3d_msaa.cpp',
  'runtime/win32/ddraw/d3d_gpublt.cpp',
  'runtime/win32/ddraw/d3d_internal.cpp',
  'runtime/win32/ddraw/d3d_v1.cpp',
  'runtime/win32/ddraw/d3d_v2.cpp',
  'runtime/win32/ddraw/d3d_v3.cpp',
  'runtime/win32/ddraw/d3d_v7.cpp',
  'runtime/win32/ddraw/d3ddev_v1.cpp',
  'runtime/win32/ddraw/d3ddev_v2.cpp',
  'runtime/win32/ddraw/d3ddev_v3.cpp',
  'runtime/win32/ddraw/d3ddev_v7.cpp',
  'runtime/win32/ddraw/d3dtex_v1.cpp',
  'runtime/win32/ddraw/d3dtex_v2.cpp',
  'runtime/win32/ddraw/d3dtex_v3.cpp',
  'runtime/win32/ddraw/d3dtex_v7.cpp',
  'runtime/win32/ddraw/d3dvb_v7.cpp',
  'runtime/win32/ddraw/d3d_viewport.cpp',
  'runtime/win32/ddraw/d3d_exec.cpp',
  include_directories: include_directories('runtime'),
  dependencies: [sdl3_dep, vulkan_dep, threads_dep],
  cpp_args: ['-DFL_STATIC_LIFT'],
  link_whole: native_present,
)


# USER32 and GDI32 (exports in each Exports.cpp).
win32_ui = static_library('flatlift_win32_ui',
  'runtime/win32/gdi32/Bitmap.cpp',
  'runtime/win32/gdi32/BitmapFont.cpp',
  'runtime/win32/gdi32/Blend.cpp',
  'runtime/win32/gdi32/D3DKMT.cpp',
  'runtime/win32/gdi32/DC.cpp',
  'runtime/win32/gdi32/DIB.cpp',
  'runtime/win32/gdi32/Drawing.cpp',
  'runtime/win32/gdi32/Exports.cpp',
  'runtime/win32/gdi32/FallbackText.cpp',
  'runtime/win32/gdi32/Font.cpp',
  'runtime/win32/gdi32/FontEngine.cpp',
  'runtime/win32/gdi32/GdiObject.cpp',
  'runtime/win32/gdi32/Helpers.cpp',
  'runtime/win32/gdi32/Palette.cpp',
  'runtime/win32/gdi32/Region.cpp',
  'runtime/win32/gdi32/State.cpp',
  'runtime/win32/gdi32/Transform.cpp',
  'runtime/win32/gdi32/TrueTypeText.cpp',
  'runtime/win32/gdi32/WidePen.cpp',
  'runtime/win32/user32/Compose.cpp',
  'runtime/win32/user32/CreateWindow.cpp',
  'runtime/win32/user32/Desktops.cpp',
  'runtime/win32/user32/Dialog.cpp',
  'runtime/win32/user32/DpiAwareness.cpp',
  'runtime/win32/user32/Exports.cpp',
  'runtime/win32/user32/EnhancementMenu.cpp',
  'runtime/win32/user32/GuestPrintf.cpp',
  'runtime/win32/user32/Helpers.cpp',
  'runtime/win32/user32/HostInput.cpp',
  'runtime/win32/user32/HostServices.cpp',
  'runtime/win32/user32/Input.cpp',
  'runtime/win32/user32/InputBridge.cpp',
  'runtime/win32/user32/Menu.cpp',
  'runtime/win32/user32/MessageQueue.cpp',
  'runtime/win32/user32/ResourceManager.cpp',
  'runtime/win32/user32/Resources.cpp',
  'runtime/win32/user32/SentMessages.cpp',
  'runtime/win32/user32/State.cpp',
  'runtime/win32/user32/Surface.cpp',
  'runtime/win32/user32/System.cpp',
  'runtime/win32/user32/Timers.cpp',
  'runtime/win32/user32/WindowClass.cpp',
  'runtime/win32/user32/WindowProc.cpp',
  'runtime/win32/user32/WindowState.cpp',
  'runtime/win32/user32/WsPrintf.cpp',
  'runtime/win32/user32/boundary.cpp',
  'runtime/win32/user32/wm/Common/FontPath.cpp',
  'runtime/win32/user32/wm/Desktop/Framebuffer.cpp',
  'runtime/win32/user32/wm/Desktop/Helpers.cpp',
  'runtime/win32/user32/wm/Desktop/IPC.cpp',
  'runtime/win32/user32/wm/Desktop/Input.cpp',
  'runtime/win32/user32/wm/Desktop/Render.cpp',
  'runtime/win32/user32/wm/Desktop/Window.cpp',
  'runtime/win32/user32/wm/host_loop.cpp',
  'runtime/win32/user32/wm/HostCanvas.cpp',
  include_directories: include_directories('runtime/win32/user32', 'runtime/win32/user32/wm',
    'runtime/win32', 'runtime'),
  dependencies: [sdl3_dep, sdl3_ttf_dep, freetype_dep, vulkan_dep, threads_dep],
  cpp_args: ['-DFL_STATIC_LIFT'],
)

# DirectDraw; its boundary.hpp shadows USER32's.
win32_ddraw = static_library('flatlift_win32_ddraw',
  'runtime/win32/ddraw/Exports.cpp',
  'runtime/win32/ddraw/HostServices.cpp',
  'runtime/win32/ddraw/State.cpp',
  'runtime/win32/ddraw/clipper.cpp',
  'runtime/win32/ddraw/core/cooperative.cpp',
  'runtime/win32/ddraw/core/create.cpp',
  'runtime/win32/ddraw/core/ddraw_internal.cpp',
  'runtime/win32/ddraw/core/display.cpp',
  'runtime/win32/ddraw/dd_v1.cpp',
  'runtime/win32/ddraw/dd_v2.cpp',
  'runtime/win32/ddraw/dd_v4.cpp',
  'runtime/win32/ddraw/dd_v7.cpp',
  'runtime/win32/ddraw/ddraw_main.cpp',
  'runtime/win32/ddraw/ddraw_object.cpp',
  'runtime/win32/ddraw/dds_v1.cpp',
  'runtime/win32/ddraw/dds_v2.cpp',
  'runtime/win32/ddraw/dds_v3.cpp',
  'runtime/win32/ddraw/dds_v4.cpp',
  'runtime/win32/ddraw/dds_v7.cpp',
  'runtime/win32/ddraw/gamma.cpp',
  'runtime/win32/ddraw/hal.cpp',
  'runtime/win32/ddraw/hel_dd.cpp',
  'runtime/win32/ddraw/hel_surf.cpp',
  'runtime/win32/ddraw/helhal.cpp',
  'runtime/win32/ddraw/palette.cpp',
  'runtime/win32/ddraw/render.cpp',
  'runtime/win32/ddraw/surface/blit.cpp',
  'runtime/win32/ddraw/surface/surface_io.cpp',
  'runtime/win32/ddraw/surface/surface_main.cpp',
  include_directories: include_directories('runtime/win32/ddraw', 'runtime/win32/user32',
    'runtime/win32/user32/wm', 'runtime/win32', 'runtime'),
  dependencies: [sdl3_dep, sdl3_ttf_dep, freetype_dep, vulkan_dep, threads_dep],
  cpp_args: ['-DFL_STATIC_LIFT'],
)

# Wine's NLS tables, compiled in: games need no Wine install (runtime/ntdll/rtl.c).
nls_data = custom_target('nls-data',
  input: files(
    'third_party/wine/nls/locale.nls', 'third_party/wine/nls/sortdefault.nls',
    'third_party/wine/nls/l_intl.nls', 'third_party/wine/nls/c_1252.nls', 'third_party/wine/nls/c_437.nls',
    'third_party/wine/nls/normnfc.nls', 'third_party/wine/nls/normnfd.nls', 'third_party/wine/nls/normnfkc.nls',
    'third_party/wine/nls/normnfkd.nls', 'third_party/wine/nls/normidna.nls'),
  output: 'nls_data.c',
  command: [python, files('runtime/ntdll/embed_nls.py'), '@OUTPUT@', '@INPUT@'],
)

# Portable C11 guest runtime + Win32/ntdll-on-Linux host library (PE32 -> Linux native)
win32_rt = static_library('flatlift_win32_rt',
  'runtime/dispatch.c',
  nls_data,
  'runtime/win32/core.c',
  'runtime/ntdll/mem.c',
  'runtime/win32/guest.cpp',
  'runtime/ntdll/file.c',
  'runtime/ntdll/proc.c',
  'runtime/ntdll/security.cpp',
  'runtime/ntdll/sync.c',
  'runtime/ntdll/time.c',
  'runtime/ntdll/thread.c',
  'runtime/ntdll/reg.c',
  'runtime/ntdll/rtl.c',
  'runtime/ntdll/bitmap.c',
  'runtime/ntdll/slist.c',
  'runtime/ntdll/except.c',
  'runtime/ntdll/wine_debug.c',
  'runtime/ntdll/charset.c',
  'runtime/ntdll/object.c',
  'runtime/ntdll/critical.c',
  'runtime/ntdll/sysinfo.c',
  'runtime/ntdll/image.c',
  'runtime/ntdll/resource.c',
  'runtime/ntdll/directory.c',
  'runtime/ntdll/version.c',
  'runtime/ntdll/cdrom/drive.cpp',
  'runtime/ntdll/cdrom/IsoReader.cpp',
  'runtime/ntdll/stubs.c',
  'runtime/win32/kernel32/mem.c',
  'runtime/win32/kernel32/file.c',
  'runtime/win32/kernel32/path.c',
  'runtime/win32/kernel32/proc.c',
  'runtime/win32/kernel32/string.c',
  'runtime/win32/kernel32/time.c',
  'runtime/win32/ole32/com.c',
  'runtime/win32/advapi32/reg.c',
  'runtime/win32/advapi32/user.c',
  'runtime/win32/advapi32/crypt.cpp',
  'runtime/win32/msvcrt/math.c',
  'runtime/win32/winmm/timer.c',
  'runtime/win32/audio/fl_audio.c',
  'runtime/win32/audio/fl_mmdev.c',
  'runtime/win32/ddraw/guest.cpp',
  'runtime/win32/ddraw/d3d_light.cpp',
  'runtime/win32/ddraw/d3d_material.cpp',
  'runtime/win32/d3d/GuestCom.cpp',
  'runtime/win32/d3d/D3DHand.cpp',
  'runtime/win32/d3d/PresentTiming.cpp',
  'runtime/win32/d3d/DxvkHost.cpp',
  'runtime/win32/d3d/DxvkLocks.cpp',
  'runtime/win32/d3d/Exports.cpp',
  host_platform_src,
  include_directories: include_directories('runtime', 'runtime/win32', 'runtime/ntdll'),
  dependencies: [m_dep, sdl3_dep, threads_dep, sdl3_ttf_dep, freetype_dep, vulkan_dep, dl_dep],
  c_args: sdl3_dep.found() ? ['-DFL_SDL'] : [],
  link_whole: [win32_ui, win32_ddraw, ddraw_vk],
)

# Guest graphics boundary tests.
ddraw_test = executable('test-ddraw-guest',
  'tests/ddraw_guest.cpp',
  'runtime/win32/core.c',
  include_directories: include_directories('runtime', 'runtime/win32'),
  dependencies: [m_dep, sdl3_dep],
  link_with: win32_rt,
  c_args: ['-Dmain=flatlift_runtime_main'],
  cpp_args: ['-UNDEBUG'],
)
test('ddraw-guest', ddraw_test)

guest_boundary_test = executable('test-guest-boundary',
  'tests/guest_boundary.cpp',
  'runtime/win32/core.c',
  include_directories: include_directories('runtime', 'runtime/win32'),
  dependencies: [m_dep, sdl3_dep, threads_dep],
  link_with: win32_rt,
  c_args: ['-Dmain=flatlift_runtime_main'],
  cpp_args: ['-UNDEBUG'],
)
test('guest-boundary', guest_boundary_test)

present_timing_test = executable('test-present-timing',
  'tests/present_timing.cpp', 'runtime/win32/d3d/PresentTiming.cpp',
  include_directories: include_directories('runtime'),
  dependencies: [threads_dep],
  cpp_args: ['-UNDEBUG'],
)
test('present-timing', present_timing_test)

if sdl3_dep.found() and vulkan_dep.found()
  d3d_scene_test = executable('test-d3d-scene',
    'tests/d3d_scene.cpp',
    'runtime/win32/core.c',
    include_directories: include_directories('runtime', 'runtime/win32'),
    dependencies: [m_dep, sdl3_dep, vulkan_dep, threads_dep],
    link_with: win32_rt,
    c_args: ['-Dmain=flatlift_runtime_main'],
    cpp_args: ['-UNDEBUG'],
  )
  test('d3d-scene', d3d_scene_test)
endif

if sdl3_dep.found() and vulkan_dep.found()
  vulkan_transfer_test = executable('test-vulkan-transfer',
    'tests/vulkan_transfer.cpp',
    include_directories: include_directories('runtime'),
    dependencies: [sdl3_dep, vulkan_dep, threads_dep],
    link_with: ddraw_vk,
    cpp_args: ['-UNDEBUG'],
  )
  test('vulkan-transfer', vulkan_transfer_test)
  native_menu_test = executable('test-native-menu-vulkan',
    'tests/native_menu_vulkan.cpp',
    include_directories: include_directories('runtime'),
    dependencies: [sdl3_dep, sdl3_ttf_dep, vulkan_dep, threads_dep],
    link_with: ddraw_vk,
    cpp_args: ['-UNDEBUG', '-Wno-missing-field-initializers'],
  )
  test('native-menu-vulkan', native_menu_test, env: ['SDL_VIDEODRIVER=dummy', 'SDL_AUDIODRIVER=dummy'])
endif

# Native C++ import-lib & spec->def generators for winedll
executable('flatlift-gen-importlibs',
  'winedll/tools/gen_importlibs.cpp',
  'src/host_apis.cpp',
)
executable('flatlift-spec2def',
  'winedll/tools/spec2def.cpp',
)

# Native C++ Unicorn differential tester
if unicorn_dep.found() and import('fs').exists('tools/difftest.cpp')
  executable('flatlift-difftest',
    'tools/difftest.cpp',
    'src/elf32.cpp',
    'src/pe32.cpp',
    include_directories: include_directories('src', 'runtime'),
    dependencies: [unicorn_dep, dl_dep, m_dep],
  )
endif
