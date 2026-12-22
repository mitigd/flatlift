# Shared port launcher

The shared, game-branded launcher for Flatlift ports. It provides Home, Setup, and
Build screens, custom game themes, folder browsing, and mouse, keyboard, and
gamepad navigation. Each port supplies its identity and assets while launcher
code stays in Flatlift.

The game name comes from the port's `fl_game_name` definition in `config/game.c`,
shared with the enhancement menu. A Fable release displays **Fable** as its title.
There are no game-name branches or game-specific themes in the shared UI code.

## Build

Requires CMake >= 3.21, a C/C++20 toolchain, SDL3 >= 3.2.6, SDL3_ttf >= 3.2,
libcurl >= 7.85, and libarchive development packages. Linux builds also use
OpenSSL for archive verification; Windows uses the system BCrypt provider. The launcher builds independently of game files, generated
code, and the game runtime. CMake uses installed packages without downloading
dependencies.

From the Flatlift repository:

```sh
cmake -S launcher -B build/launcher \
  -DPORT_GAME_CONFIG=/path/to/Fable/config/game.c \
  -DPORT_LAUNCHER_THEME=/path/to/Fable/assets/launcher/theme.ini
cmake --build build/launcher
./build/launcher/port-launcher
```

`PORT_GAME_CONFIG` selects the port's C source defining `fl_game_name`.
`PORT_LAUNCHER_THEME` selects its theme and companion assets.
`PORT_SOURCE_DIR` selects the port source directory; when it contains
`port-build.ini`, the build packages that file and the port’s `config/` and
`overrides/` directories under `source/` beside the launcher. Without these options,
the launcher uses the title “Example Game” and generic fallback colors.

The launcher is a separate executable and does not require the game runtime to
use the same SDL version. Windows x86_64 and Linux x86_64 launcher builds are
supported. Windows distributions include SDL3 and SDL3_ttf DLLs; the download and
archive libraries can be linked statically.

## Port-owned themes and assets

Keep each game's theme in that game's repository:

```text
Fable/
├── config/game.c
├── assets/launcher/
│   ├── theme.ini
│   └── hero.png                   # optional permitted artwork
└── third_party/flatlift/
    └── launcher/                  # shared implementation
```

Themes use UTF-8 `key=value` entries. Colors use `#RRGGBB`; lines beginning with
`#` are comments. Omitted colors retain the generic defaults. Supported keys:

| Key | Purpose |
| --- | --- |
| `background` | Main window background |
| `surface` | Sidebar, cards, and secondary controls |
| `raised` | Focused and hovered control surfaces |
| `border` | Panel borders and separators |
| `text` | Primary text |
| `muted` | Supporting text |
| `accent` | Primary actions and highlights |
| `accent_text` | Text on primary actions |
| `hero` | Hero panel fallback background |
| `tagline` | Hero text under the game's name |
| `home_label`, `home_title` | Home page heading and its small label above |
| `hero_label`, `hero_note` | Small label at the top of the hero panel, and the line at its bottom |
| `sidebar_note`, `sidebar_footer` | Text at the bottom of the sidebar (wide windows) |
| `artwork` | Optional BMP or PNG hero artwork, relative to the theme file |
| `artwork_align` | `top`, `center` (default) or `bottom`: the part of the artwork kept when it is cropped to fit |

Text keys left out keep the launcher's default; an empty value hides the line.

The build copies the selected theme and its companion assets into `assets/port/`
beside the executable. Rerun CMake after editing the port's theme or assets.
The bundled Noto Sans font (SIL OFL), DejaVu Sans as its fallback for symbols, and their licenses are copied into `assets/`.

For theme development, load the original port-owned file directly:

```sh
./build/launcher/port-launcher \
  --theme /path/to/Fable/assets/launcher/theme.ini
```

Missing artwork uses the procedural background. Include only artwork and other
assets permitted for distribution. Text renders at drawable resolution, aligned
to physical pixels, with light hinting and without an extra texture smoothing pass.

## Navigation

| Action | Keyboard | Gamepad |
| --- | --- | --- |
| Move focus | Tab / Shift+Tab, Up / Down | D-pad Up / Down or left stick |
| Select | Enter / Space | South face button |
| Back | Escape | East face button |
| Switch screens | Left / Right | Left / Right shoulder |

Mouse controls support pointing and clicking. Gamepads support hotplug; stick
navigation uses a dead zone and timed repeat. Focus remains visible while using
keyboard or controller navigation.

Setup includes an in-app directory browser and an optional SDL3 native folder
dialog. Gamepad users can select folders without an external picker. Layout
adapts between compact and wide windows, with high-DPI text rendering.
The build/data folder defaults to `build/` beside the launcher executable and
can be changed with **Choose folder**. It is created when needed for a build.

## Automatic build-tool setup

On startup the launcher checks for its pinned toolchain in the shared Flatlift
folder. If the tools are already installed, it shows **Build tools are ready**
and enables the build workflow. Otherwise it asks whether to download them.
**Not now** leaves the launcher usable and makes no network request.

**Download tools** starts a background GitHub download with byte progress,
verification, and archive extraction. The ready state appears only after a
completed installation is published. Cancellation and failures offer retry;
verified archives can be reused after an extraction failure. Concurrent launchers
coordinate their installation through a shared lock.

| Host | Shared Flatlift folder | Default download |
| --- | --- | --- |
| Linux | `$XDG_DATA_HOME/flatlift`, falling back to `~/.local/share/flatlift` | Flatlift Linux SDK 21.1.8-1 (Clang, glibc 2.28 sysroot, libc++), about 43 MiB, from this repository's `sdk-21.1.8-1` release |
| Windows | `%LOCALAPPDATA%\Flatlift` | LLVM-MinGW UCRT 20261020, about 182 MiB |

Without a local Flatlift folder (see [Game builds](#game-builds)) the build tools
also include Flatlift's runtime for the host, downloaded the same way from this
repository's release: the `flatlift` CLI, runtime libraries and sources, and the
Wine DLLs (`tools/port/package-runtime.sh`). The dialog shows both as one
download.

Toolchains are stored beneath `toolchains/` and verified archives beneath
`downloads/`. Set `FLATLIFT_HOME` to relocate the shared folder. Another port
requiring the same toolchain finds and reuses it; installing a new version keeps
existing versions intact. No package manager is invoked.

A distribution can select another pinned bundle with `--toolchain FILE`. The
UTF-8 `key=value` file requires `id`, `version`, `host`, HTTPS `url`, `sha256`,
compressed `bytes`, and relative `compiler`/`cxx` executable paths (`cxx` is
optional). `--runtime FILE` selects a runtime archive the same way, with
`compiler=build/linux/flatlift` (Windows: `build/windows/flatlift.exe`). Archives may
contain the tools at their root or inside one enclosing directory. The shipped
pins are defined in `Toolchain.cpp`. Only trusted distribution configuration
should select a toolchain.

`flatlift-tools --status` and `flatlift-tools --install` expose the same installer
without a window, emitting versioned JSON events. Both accept `--toolchain FILE`
and `--home DIR` for distribution validation and isolated testing.

## Game builds

Build failures show a readable explanation and next action, including missing
folders, missing package files, and unavailable host support. Early failures are
recorded in the on-screen log and, when the data folder is writable, on disk.

The Build screen runs real tools and keeps its log in the selected data folder's
`logs/build.log`. Supply a port with `--port DIR` during development, or put its
source package under `source/` beside the launcher. A port declares its inputs in
`port-build.ini`:

```ini
guest=GAME.EXE
output=game-native
dll=kernel32.dll
dll=kernelbase.dll
dll=advapi32.dll
dll=winmm.dll
```

| Key | Meaning |
| --- | --- |
| `guest` | Game executable, in the player's game folder |
| `output` | Name of the native build |
| `dll` | Wine DLL to lift, from Flatlift's prepared set. Repeatable |
| `game_dll` | DLL to lift from the player's game folder. Repeatable |
| `live_code` | Hex address range `lo-hi` of code the game patches as it runs: its immediates are read from memory (flatlift's `FL_LIVE_CODE`). One range a line; repeatable |

DLLs are lifted in the order listed, `dll` and `game_dll` together.

The builder lifts the declared executable and DLLs, compiles generated code and
port sources using the downloaded compiler (several files at once: half the
logical cores, fewer if available memory is under 1 GiB a job), links the native
game, and publishes a new build without replacing a previous successful build on
failure.
The Flatlift folder is, in order: `--flatlift DIR`, `FLATLIFT_ROOT`, a `flatlift/`
folder beside the launcher, the port's `third_party/flatlift` submodule, and
otherwise the downloaded runtime. `--runtime FILE` always uses the downloaded
runtime.

The Linux build uses the downloaded SDK (`tools/port/linux-sdk.sh`) and
`build/linux/` in the Flatlift folder (`tools/port/linux-runtime.sh`): `flatlift`,
the runtime libraries, and static SDL3/SDL3_ttf/FreeType with a link stub for
`libvulkan.so.1`. Nothing comes from the host's compiler or development packages.
The game is one executable that needs only glibc 2.28 or newer and the GPU
driver's Vulkan loader; SDL3 loads the display and audio libraries at run time.

The Windows build uses `build/windows/` in the Flatlift folder: `flatlift.exe`,
the runtime libraries, and SDL3/SDL3_ttf/FreeType/Vulkan import libraries and
DLLs. `tools/port/windows-runtime.sh [DEST]` cross-builds and stages it from
Linux; with `DEST` it writes a complete bundle. The game is
linked as `<output>.exe`, with SDL3.dll and SDL3_ttf.dll copied beside it.

Setup's **Game discs** list holds the CD images for drive D:, in disc order
(ISO, or CUE with its BIN). Choosing a game folder fills it with the CUE sheets
(or else ISOs) found there; **Add disc** picks more through the in-app browser
or the system file picker. A non-empty list is written to the build's
`config/cd.c` and replaces the port's own `config/cd.c`; an empty list keeps the
port's.

A successful build records the game and the original executable it runs in
`current-build.txt` in the data folder. When it is present, Home and Build offer
**Play game**, which starts the build from the game folder.
Builds are not yet checked against port or Flatlift updates.

Folder selections currently last for the session; original game files remain
untouched.

## Visual checks

Capture a screen without opening a desktop window:

```sh
SDL_VIDEODRIVER=dummy ./build/launcher/port-launcher \
  --screen home --screenshot build/launcher/home.bmp
SDL_VIDEODRIVER=dummy ./build/launcher/port-launcher \
  --screen setup --width 860 --height 650 --screenshot build/launcher/setup.bmp
```

`--screen` accepts `home`, `setup`, or `build`. A missing toolchain opens the
setup prompt over the selected screen. Screenshot mode uses SDL's software renderer, writes a BMP,
and exits after one frame. `--quit-after N` exits after N seconds. Interactive
runs use the renderer selected by SDL3 and print its name on startup.
