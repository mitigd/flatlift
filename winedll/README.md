# flatlift/winedll

Builds selected user-mode DLLs from `third_party/wine` as ordinary 32-bit Windows PE32 DLLs (`i686-w64-mingw32-gcc`, `-mno-sse -mno-sse2`) that **`flatlift` statically lifts alongside the game**.

## How it works

1. `flatlift-gen-importlibs` (native C++) scans `runtime/**/*.c` for `ApiDef` registrations and generates `libkernel32.a`, `libuser32.a`, etc. strictly from the APIs `flatlift` actually implements.
2. Wine DLLs (`lz32`, `winmm`, `msacm32`, `avifil32`, `msvfw32`, `dsound`, etc.) link **only** against those generated import libraries + `shim/wine_shim.c` (no default MinGW system import libs). Missing host APIs fail immediately at link time with exact symbol names.
3. The resulting PE32 DLLs in `winedll/build/bin/` are passed to `flatlift --recomp <game.exe> --dll ...` and statically lifted into the same flat 32-bit address space as the game.

## Build

```bash
# 0. Apply Flatlift's changes to the pinned Wine submodule (third_party/wine-patches)
sh tools/patch-wine.sh

# 1. Build flatlift + flatlift-gen-importlibs
ninja -C build

# 2. Generate import libraries from runtime/ (ntdll is in runtime/ntdll)
./build/flatlift-gen-importlibs runtime winedll/build/implib
#    It also writes a minimal msvcrt import library; the full one replaces it in step 3.
rm -f winedll/build/implib/libmsvcrt.a winedll/build/implib/msvcrt.def

# 3. Cross-build Wine PE32 DLLs
cmake -S winedll -B winedll/build -G Ninja -DCMAKE_TOOLCHAIN_FILE=winedll/toolchain-i686.cmake
ninja -C winedll/build   # avifil32 does not link yet: name the DLL targets you need
```

## Debug output

The Wine DLLs' `ERR`/`FIXME`/`WARN`/`TRACE` messages go through the host ntdll
(`runtime/ntdll/wine_debug.c`). Set `WINEDEBUG` as in Wine, e.g.
`WINEDEBUG=err+all,fixme+all,+dsound`. Unset, every channel is off. The DLLs are
built with `WINE_NO_DEBUG_MSGS` and `WINE_NO_TRACE_MSGS`, so only `ERR` is
compiled in; drop those defines in `CMakeLists.txt` for the rest.
