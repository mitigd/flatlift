# Flatlift

Flatlift statically recompiles 32-bit Windows games into native **Windows** and
**Linux** x86_64 executables. It needs no emulator, no Wine prefix and no
installer. A game port supplies its configuration and overrides; the player
supplies the game, and the port is built on their machine.

## How it works

```text
GAME.EXE + Wine DLLs (PE32) ──flatlift──▶ C11 ──clang/gcc──▶ native game
                                                    ▲
                                  Flatlift runtime ─┘
```

- **Recompiler** (`src/`, C++20 and Capstone). It loads the game's PE32 image and
  the Wine DLLs it uses into one flat 32-bit address space. Then it discovers
  functions and emits portable C11. Guest registers and flags become plain C
  locals, so the compiler can keep them in host registers. Unsupported
  instructions become loud `TRAP`s, never guesses.
- **Wine DLLs above the NT boundary** (`winedll/`). `kernel32`, `kernelbase`,
  `advapi32`, `winmm`, `dsound`, `dinput` and others are built from Wine as
  ordinary PE32 DLLs and recompiled with the game. Their import libraries come
  only from what the runtime implements, so a missing API fails at link time.
- **Host runtime** (`runtime/`).
  - `ntdll`: files, memory, registry, threads, time and the CD-ROM.
  - `user32`, `gdi32`, `ddraw`, `d3d8` and `d3d9`: SDL3 and Vulkan; D3D8/9 go through
    DXVK or the system `d3d8.dll`/`d3d9.dll`.
  - A platform layer (`runtime/host/`) for the Linux and Windows hosts.

## Why Wine DLLs: a playable game first

Most static recompilation projects can't run anything until every Windows API
the game calls has been rewritten by hand. A typical game imports hundreds of
functions across kernel32, winmm, dsound, advapi32 and more. That is months of
work before the first frame, and every function is a new chance for a bug.

Flatlift takes a shortcut. Wine already implements the Windows user-mode API,
and decades of real programs have tested it. Flatlift builds those Wine
DLLs as ordinary Windows DLLs and recompiles them **together with the game**,
into the same native executable. The runtime only has to provide the much
smaller layer underneath them: ntdll (memory, files, threads, the registry) plus
graphics, input and audio. A newly recompiled game can reach its menus and be
played long before any API work that a hand-written approach would need first.

**Wine is a means, not the goal.** Flatlift isn't a Wine distribution or a
compatibility layer, and there is no Wine prefix, wineserver or `wine` command.
Wine's code is compiled into the game and is there to get the game running, so
the recompilation work can start from a game that already plays. Then, as a port
learns the game, it replaces whole subsystems with native code through
overrides: a DirectDraw presenter becomes a native Vulkan one, and a
middleware sound library becomes native audio. Replacements go in one function
at a time, the original stays callable, and every step is checked against a
build that already plays. Over time a port leans on Wine less and less.

## Features

- **Overrides.** A port can replace any function of any lifted image, or supply
  a DLL's exports natively, from `overrides/<image>/<concern>/`. The original
  stays callable.
- **Self-contained ports.** Registry values, the Windows version and default
  disc images are compiled into the port. Nothing is installed or read from a
  `registry.dat`.
- **Disc images.** CUE/BIN or ISO images are mounted read-only as `D:`;
  Ctrl+Shift+D switches discs.
- **Enhancement menu.** An in-game overlay for presentation and frame-limit
  settings. Open it with Shift + `` ` `` or Select + Start.
- **Launcher.** A game-branded launcher sets up a port, downloads pinned build
  tools, builds the game and runs it. See [launcher/README.md](launcher/README.md).

## Ports

| Game | Port | Platforms | Notes |
| --- | --- | --- | --- |
| *Fable* (1996, Telstar) | [fable-1996-recomp](https://github.com/mitigd/fable-1996-recomp) | Linux, Windows | Native Vulkan presenter and SDL3 audio replace DirectDraw and the SOS sound library |

A port is a small folder: `port-build.ini`, `config/`, `overrides/` and a
launcher theme. Flatlift is vendored in it at a pinned revision. Ports ship no
game code or data. Fable's repository is a complete example.

```ini
# port-build.ini
guest=FABLE.EXE
output=fable
dll=kernel32.dll
dll=kernelbase.dll
dll=advapi32.dll
dll=winmm.dll
```

## Building

Requirements:

- Meson, Ninja and a C11/C++20 compiler (Clang recommended).
- Capstone, SDL3 3.2.12 or newer, SDL3_ttf, FreeType and Vulkan.
- An `i686-w64-mingw32` cross compiler, for the Wine DLLs.
- `glslc`, only to edit shaders: `tools/embed-shaders.sh` rebuilds the embedded
  SPIR-V headers.

```sh
git clone --recursive https://github.com/mitigd/flatlift flatlift
cd flatlift

# Recompiler and runtime
meson setup build
ninja -C build

# Wine DLLs
./build/flatlift-gen-importlibs runtime winedll/build/implib
cmake -S winedll -B winedll/build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=winedll/toolchain-i686.cmake
ninja -C winedll/build
```

For Windows, `tools/port/windows-runtime.sh [DEST]` cross-builds the runtime with
llvm-mingw and stages a bundle for the launcher. The launcher builds separately
with CMake ([launcher/README.md](launcher/README.md)).

A port's release launchers come from `tools/port/linux-appimage.sh PORT_DIR`
(`<Game>-x86_64.AppImage`) and `tools/port/windows-launcher.sh PORT_DIR`
(`<Game>-windows-x86_64.zip`).

Recompiling by hand, without the launcher:

```sh
./build/flatlift --info GAME.EXE
./build/flatlift --recomp GAME.EXE \
  --dll winedll/build/bin/kernel32.dll --dll winedll/build/bin/kernelbase.dll \
  --overrides /path/to/port/overrides -o gen
```

## Layout

```text
src/          recompiler: PE32 loader, analysis, C emitter, overrides
runtime/      host runtime: ntdll, win32 (user32, gdi32, ddraw, d3d, …), host, menu
winedll/      Wine DLL build and generated import libraries
launcher/     port launcher and build-tool installer
tools/port/   port build helpers and Windows runtime packaging
third_party/  wine, dxvk
tests/        runtime and boundary tests
```

## License

Flatlift is released under the [MIT License](LICENSE). Bundled third-party code
keeps its own license:

| Component | License | Location |
| --- | --- | --- |
| Wine | LGPL-2.1-or-later | `third_party/wine` (submodule) |
| DXVK, with Flatlift's patches | zlib | `third_party/dxvk` (submodule), `third_party/dxvk-patches/` |
| AMD FidelityFX FSR 1 | MIT | `runtime/presentation/fsr1/` |
| Noto Sans | SIL OFL 1.1 | `launcher/assets/` |
| DejaVu Sans | Bitstream Vera / DejaVu | `runtime/menu/assets/` |

Capstone, SDL3 and the other libraries are linked from the system or downloaded.

Flatlift contains no game code or data, and it is not affiliated with any game's
developers or publishers.
