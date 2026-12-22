cmake_minimum_required(VERSION 3.20)
project(flatlift_winedll C)

set(WINE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/wine" CACHE PATH "Path to third_party/wine")
set(IMPLIB_DIR "${CMAKE_CURRENT_BINARY_DIR}/implib" CACHE PATH "Generated flatlift import libs")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")

find_program(FLATLIFT_DLLTOOL NAMES i686-w64-mingw32-dlltool dlltool REQUIRED)
file(MAKE_DIRECTORY "${IMPLIB_DIR}")
add_custom_command(OUTPUT "${IMPLIB_DIR}/libmsvcrt.a"
    COMMAND ${FLATLIFT_DLLTOOL} -k -d "${CMAKE_CURRENT_SOURCE_DIR}/defs/msvcrt.def"
            -l "${IMPLIB_DIR}/libmsvcrt.a"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/defs/msvcrt.def"
    VERBATIM)
add_custom_target(msvcrt_implib DEPENDS "${IMPLIB_DIR}/libmsvcrt.a")

add_library(wine_shim STATIC shim/wine_shim.c shim/crt_shim.c shim/guids.c)
target_compile_options(wine_shim PRIVATE -Wall -Wno-builtin-declaration-mismatch -fno-builtin)
# For Wine's own C runtime (msvcrt), which defines the allocator, the CRT and the
# winecrt0 SEH helpers itself: only the GUIDs. Wine's debug channels
# (__wine_dbg_*) come from the host ntdll (runtime/ntdll/wine_debug.c).
add_library(wine_shim_nocrt STATIC shim/guids.c)
target_compile_options(wine_shim_nocrt PRIVATE -Wall -Wno-builtin-declaration-mismatch -fno-builtin)

# Helper to build an upstream Wine DLL as a standalone 32-bit PE32 DLL linked ONLY
# against flatlift's generated import libraries (no default MinGW system import libs).
function(flatlift_wine_dll name)
    cmake_parse_arguments(ARG "NOCRT" "DEF;ENTRY" "SOURCES;LIBS;DEFS" ${ARGN})
    add_library(${name} SHARED ${ARG_SOURCES} ${ARG_DEF})
    set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX ".dll")
    target_include_directories(${name} PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/include"
        "${WINE_SRC}/include"
        "${WINE_SRC}/include/msvcrt"
        "${WINE_SRC}/dlls/${name}"
    )
    target_compile_definitions(${name} PRIVATE
        __WINESRC__
        __WINE_PE_BUILD
        WIN32_LEAN_AND_MEAN
        WINE_NO_TRACE_MSGS
        WINE_NO_DEBUG_MSGS
        _CRTIMP=
        ${ARG_DEFS}
    )
    target_compile_options(${name} PRIVATE -Wno-unused-function -Wno-unused-parameter -Wno-sign-compare)
    target_link_directories(${name} PRIVATE "${IMPLIB_DIR}")
    set(entry_flag "")
    if(ARG_ENTRY)
        set(entry_flag "-Wl,-e,${ARG_ENTRY}")
    endif()
    target_link_options(${name} PRIVATE
        -nostdlib
        -Wl,--add-stdcall-alias
        -Wl,--enable-stdcall-fixup
        -Wl,--image-base,0x10000000
        ${entry_flag}
    )
    if(ARG_NOCRT)
        target_link_libraries(${name} PRIVATE wine_shim_nocrt ${ARG_LIBS} gcc)
    else()
        target_link_libraries(${name} PRIVATE wine_shim ${ARG_LIBS} gcc)
    endif()
endfunction()

# Example Wine DLL: msasn1.dll (verifies the full Wine -> PE32 -> flatlift pipeline)
flatlift_wine_dll(msasn1
    SOURCES "${WINE_SRC}/dlls/msasn1/main.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/msasn1.def"
    ENTRY "_DllMainCRTStartup@12"
    LIBS ntdll
)

# Phase 1 Sweet Spot: Wine's kernelbase.dll over flatlift's runtime/ntdll/
flatlift_wine_dll(kernelbase
    SOURCES
        "${WINE_SRC}/dlls/kernelbase/memory.c"
        "${WINE_SRC}/dlls/kernelbase/sync.c"
        "${WINE_SRC}/dlls/kernelbase/file.c"
        "${WINE_SRC}/dlls/kernelbase/path.c"
        "${WINE_SRC}/dlls/kernelbase/string.c"
        "${WINE_SRC}/dlls/kernelbase/locale.c"
        "${WINE_SRC}/dlls/kernelbase/process.c"
        "${WINE_SRC}/dlls/kernelbase/thread.c"
        "${WINE_SRC}/dlls/kernelbase/loader.c"
        "${WINE_SRC}/dlls/kernelbase/registry.c"
        "${WINE_SRC}/dlls/kernelbase/debug.c"
        "${WINE_SRC}/dlls/kernelbase/console.c"
        "${WINE_SRC}/dlls/kernelbase/security.c"
        "${WINE_SRC}/dlls/kernelbase/version.c"
        "${WINE_SRC}/dlls/kernelbase/volume.c"
        "${WINE_SRC}/dlls/kernelbase/main.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/kernelbase.def"
    DEFS WINBASEAPI= WINADVAPI= WINUSERAPI= WINSHLWAPI=
    ENTRY "_DllMain@12"
    LIBS ntdll
)

# Phase 1 Sweet Spot: Wine's kernel32.dll over Wine's kernelbase.dll + flatlift's runtime/ntdll/
flatlift_wine_dll(kernel32
    SOURCES
        "${WINE_SRC}/dlls/kernel32/atom.c"
        "${WINE_SRC}/dlls/kernel32/comm.c"
        "${WINE_SRC}/dlls/kernel32/computername.c"
        "${WINE_SRC}/dlls/kernel32/console.c"
        "${WINE_SRC}/dlls/kernel32/debugger.c"
        "${WINE_SRC}/dlls/kernel32/file.c"
        "${WINE_SRC}/dlls/kernel32/heap.c"
        "${WINE_SRC}/dlls/kernel32/kernel_main.c"
        "${WINE_SRC}/dlls/kernel32/locale.c"
        "${WINE_SRC}/dlls/kernel32/lzexpand.c"
        "${WINE_SRC}/dlls/kernel32/module.c"
        "${WINE_SRC}/dlls/kernel32/path.c"
        "${WINE_SRC}/dlls/kernel32/powermgnt.c"
        "${WINE_SRC}/dlls/kernel32/process.c"
        "${WINE_SRC}/dlls/kernel32/profile.c"
        "${WINE_SRC}/dlls/kernel32/resource.c"
        "${WINE_SRC}/dlls/kernel32/sync.c"
        "${WINE_SRC}/dlls/kernel32/tape.c"
        "${WINE_SRC}/dlls/kernel32/thread.c"
        "${WINE_SRC}/dlls/kernel32/toolhelp.c"
        "${WINE_SRC}/dlls/kernel32/version.c"
        "${WINE_SRC}/dlls/kernel32/virtual.c"
        "${WINE_SRC}/dlls/kernel32/volume.c"
        "shim/kernel32_fwd.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/kernel32.def"
    DEFS _KERNEL32_ _NORMALIZE_
    ENTRY "_DllMain@12"
    LIBS kernelbase ntdll
)

# Wine multimedia DLL: winmm.dll (time, mmio, mci, wave, playsound)
flatlift_wine_dll(winmm
    SOURCES
        "${WINE_SRC}/dlls/winmm/driver.c"
        "${WINE_SRC}/dlls/winmm/joystick.c"
        "${WINE_SRC}/dlls/winmm/lolvldrv.c"
        "${WINE_SRC}/dlls/winmm/mci.c"
        "${WINE_SRC}/dlls/winmm/mmio.c"
        "${WINE_SRC}/dlls/winmm/playsound.c"
        "${WINE_SRC}/dlls/winmm/time.c"
        "${WINE_SRC}/dlls/winmm/waveform.c"
        "${WINE_SRC}/dlls/winmm/winmm.c"
        "shim/winmm_dinput_stub.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/winmm.def"
    DEFS _WINMM_
    ENTRY "_DllMain@12"
    LIBS kernel32 kernelbase user32 ole32 advapi32 ntdll
)
# Keep the source-defined exports alongside the timer forwarders in the .def.
target_link_options(winmm PRIVATE -Wl,--export-all-symbols)

# Wine multimedia DLLs for King's Quest 8 (msvfw32, avifil32, dsound)
flatlift_wine_dll(msvfw32
    SOURCES
        "${WINE_SRC}/dlls/msvfw32/drawdib.c"
        "${WINE_SRC}/dlls/msvfw32/mciwnd.c"
        "${WINE_SRC}/dlls/msvfw32/msvideo_main.c"
    ENTRY "_DllMainCRTStartup@12"
    LIBS winmm kernel32 kernelbase user32 gdi32 ole32 advapi32 ntdll
)

flatlift_wine_dll(avifil32
    SOURCES
        "${WINE_SRC}/dlls/avifil32/acmstream.c"
        "${WINE_SRC}/dlls/avifil32/api.c"
        "${WINE_SRC}/dlls/avifil32/avifile.c"
        "${WINE_SRC}/dlls/avifil32/editstream.c"
        "${WINE_SRC}/dlls/avifil32/extrachunk.c"
        "${WINE_SRC}/dlls/avifil32/factory.c"
        "${WINE_SRC}/dlls/avifil32/getframe.c"
        "${WINE_SRC}/dlls/avifil32/icmstream.c"
        "${WINE_SRC}/dlls/avifil32/tmpfile.c"
        "${WINE_SRC}/dlls/avifil32/wavfile.c"
    ENTRY "_DllMainCRTStartup@12"
    LIBS msvfw32 winmm kernel32 kernelbase user32 ntdll
)

flatlift_wine_dll(dsound
    SOURCES
        "${WINE_SRC}/dlls/dsound/buffer.c"
        "${WINE_SRC}/dlls/dsound/capture.c"
        "${WINE_SRC}/dlls/dsound/dsound.c"
        "${WINE_SRC}/dlls/dsound/dsound_main.c"
        "${WINE_SRC}/dlls/dsound/duplex.c"
        "${WINE_SRC}/dlls/dsound/mixer.c"
        "${WINE_SRC}/dlls/dsound/primary.c"
        "${WINE_SRC}/dlls/dsound/propset.c"
        "${WINE_SRC}/dlls/dsound/sound3d.c"
        "${WINE_SRC}/libs/dxguid/dxguid.c"
        "shim/dsound_guids.c"
        "shim/dsound_stubs.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/dsound.def"
    DEFS _MSVCR_VER=110
    ENTRY "_DllMainCRTStartup@12"
    # ntdll ahead of msvcrt: its _vsnprintf family and atoi, so ports need no msvcrt.
    LIBS winmm kernel32 kernelbase user32 ole32 advapi32 ntdll msvcrt
)
target_compile_options(dsound PRIVATE -fno-builtin)
add_dependencies(dsound msvcrt_implib)

# Wine's C runtime: msvcrt.dll, as project-destiny builds it. Wine DLLs that
# import msvcrt (mmdevapi, dsound) run on it; a port lifts it with --dll. Its
# math comes from Wine's bundled musl (MUSL_PE_LIBS), built from the source list
# in libs/musl/Makefile.in.
file(READ "${WINE_SRC}/libs/musl/Makefile.in" musl_makefile)
string(REGEX MATCHALL "src/[A-Za-z0-9_/]+\\.c" musl_rel "${musl_makefile}")
list(TRANSFORM musl_rel PREPEND "${WINE_SRC}/libs/musl/")
add_library(wine_musl STATIC ${musl_rel})
target_include_directories(wine_musl PRIVATE
    "${WINE_SRC}/libs/musl/src/internal"
    "${WINE_SRC}/libs/musl/arch/generic"
    "${WINE_SRC}/include/msvcrt"
    "${WINE_SRC}/include"
)
target_compile_definitions(wine_musl PRIVATE _ACRTIMP= _NO_CRT_MATH_INLINE __WINE_PE_BUILD)
target_compile_options(wine_musl PRIVATE -fno-builtin -w)

file(READ "${WINE_SRC}/dlls/msvcrt/Makefile.in" msvcrt_makefile)
string(REGEX MATCHALL "[A-Za-z0-9_]+\\.c" msvcrt_rel "${msvcrt_makefile}")
# Files marked "#pragma makedep implib" (crt_*.c, iob.c, onexit.c, ...) go in
# Wine's import library, not the DLL.
set(msvcrt_dll_rel "")
foreach(f IN LISTS msvcrt_rel)
    file(STRINGS "${WINE_SRC}/dlls/msvcrt/${f}" implib_pragma REGEX "^#pragma makedep implib")
    if(NOT implib_pragma)
        list(APPEND msvcrt_dll_rel "${f}")
    endif()
endforeach()
set(msvcrt_rel ${msvcrt_dll_rel})
list(TRANSFORM msvcrt_rel PREPEND "${WINE_SRC}/dlls/msvcrt/")
# winecrt0's exception and setjmp helpers (__wine_exception_ctx_handler, ...).
flatlift_wine_dll(msvcrt NOCRT
    SOURCES ${msvcrt_rel}
        "${WINE_SRC}/libs/winecrt0/exception.c"
        "${WINE_SRC}/libs/winecrt0/setjmp.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/msvcrt_wine.def"
    DEFS _CORECRT_BUILD _MSVCR_VER=0
    ENTRY "_DllMain@12"
    LIBS wine_musl kernel32 kernelbase advapi32 user32 ntdll
)
target_compile_options(msvcrt PRIVATE -fno-builtin)

# Wine's audio endpoint API: mmdevapi.dll over flatlift's host driver
# (fl_mmdev.dll!fl_mmdev_call in runtime/win32/audio/fl_mmdev.c, in place of
# winepulse/winealsa). winmm's waveOut runs on it.
flatlift_wine_dll(mmdevapi
    SOURCES
        "${WINE_SRC}/dlls/mmdevapi/audiosessionmanager.c"
        "${WINE_SRC}/dlls/mmdevapi/audiovolume.c"
        "${WINE_SRC}/dlls/mmdevapi/client.c"
        "${WINE_SRC}/dlls/mmdevapi/devenum.c"
        "${WINE_SRC}/dlls/mmdevapi/main.c"
        "${WINE_SRC}/dlls/mmdevapi/session.c"
        "${WINE_SRC}/dlls/mmdevapi/spatialaudio.c"
        "shim/mmdevapi_stubs.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/mmdevapi.def"
    DEFS _MSVCR_VER=110
    ENTRY "_DllMainCRTStartup@12"
    # ntdll ahead of msvcrt: its _vsnprintf family and atoi, so ports need no msvcrt.
    LIBS winmm kernel32 kernelbase user32 ole32 advapi32 fl_mmdev ntdll msvcrt
)
target_compile_options(mmdevapi PRIVATE -fno-builtin)
add_dependencies(mmdevapi msvcrt_implib)

# DirectInput for MDK Perf Tool: dinput.dll over hid.dll + cfgmgr32.dll (device enumeration)
flatlift_wine_dll(hid
    SOURCES
        "${WINE_SRC}/dlls/hid/hidd.c"
        "${WINE_SRC}/dlls/hid/hidp.c"
    ENTRY "_DllMainCRTStartup@12"
    LIBS kernel32 kernelbase ntdll
)

flatlift_wine_dll(cfgmgr32
    SOURCES
        "${WINE_SRC}/dlls/cfgmgr32/cfgmgr32.c"
    ENTRY "_DllMainCRTStartup@12"
    LIBS kernel32 kernelbase advapi32 ntdll
)

set(DINPUT_SOURCES
    "${WINE_SRC}/dlls/dinput/ansi.c"
    "${WINE_SRC}/dlls/dinput/data_formats.c"
    "${WINE_SRC}/dlls/dinput/device.c"
    "${WINE_SRC}/dlls/dinput/dinput.c"
    "${WINE_SRC}/dlls/dinput/dinput_main.c"
    "${WINE_SRC}/dlls/dinput/joystick_hid.c"
    "${WINE_SRC}/dlls/dinput/keyboard.c"
    "${WINE_SRC}/dlls/dinput/mouse.c"
    "shim/dinput_shim.c"
)

flatlift_wine_dll(dinput
    SOURCES ${DINPUT_SOURCES}
    DEFS DIRECTINPUT_VERSION=0x0700
    ENTRY "_DllMain@12"
    LIBS hid cfgmgr32 kernel32 kernelbase user32 gdi32 ole32 advapi32 ntdll
)

flatlift_wine_dll(dinput8
    SOURCES ${DINPUT_SOURCES}
    DEFS DIRECTINPUT_VERSION=0x0800
    ENTRY "_DllMain@12"
    LIBS hid cfgmgr32 kernel32 kernelbase user32 gdi32 ole32 advapi32 ntdll
)
target_include_directories(dinput8 PRIVATE "${WINE_SRC}/dlls/dinput")

# advapi32.dll: Wine's registry.c plus the Reg* functions Wine re-exports from kernelbase,
# so guest Reg* calls reach flatlift's NT registry. Other advapi32 imports stay on the host.
# (Target is not called "advapi32": that name is the host import library other DLLs link.)
flatlift_wine_dll(wine_advapi32
    SOURCES "${WINE_SRC}/dlls/advapi32/registry.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/advapi32.def"
    DEFS WINADVAPI=
    ENTRY "_DllMainCRTStartup@12"
    LIBS kernelbase kernel32 ntdll
)
set_target_properties(wine_advapi32 PROPERTIES OUTPUT_NAME advapi32 ARCHIVE_OUTPUT_NAME wine_advapi32)

# Wine's lz32.dll: forwarders to kernel32's LZ functions (lzexpand.c), as lz32.spec has them.
flatlift_wine_dll(lz32
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/shim/lz32_main.c"
    DEF "${CMAKE_CURRENT_SOURCE_DIR}/defs/lz32.def"
    ENTRY "_DllMainCRTStartup@12"
    LIBS kernel32 ntdll
)
