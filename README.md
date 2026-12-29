# NCAA Football 14 Recompiled

A native Windows, Linux, and macOS port of NCAA Football 14 (Xbox 360), made with
the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk). You need your own
disc image. No game content is included here or in the releases.

## Screenshots

| | |
|---|---|
| ![First run: select your game files](screenshots/readme/first-run.png) | ![Second step: add College Football Revamped, or skip](screenshots/readme/revamped.png) |
| ![The launcher](screenshots/readme/launcher.png) | ![The controls page](screenshots/readme/controls.png) |

## Playing

Download from the Releases page.

- **Windows:** extract the zip anywhere and run `ncaafootball14.exe`. Windows
  will say it protected your PC because the build is not signed: More info,
  then Run anyway.
- **Linux:** make the AppImage executable and run it.
- **Steam Deck / SteamOS:** download the Linux `.AppImage` (or run
  `./tools/steamdeck_install.sh NCAAFootball14-x86_64.AppImage` in Desktop
  Mode to add it to your Applications menu and pre-extract your `.iso` from
  `~/Downloads` or microSD `/run/media/mmcblk0p1`), then add it to Steam as a
  Non-Steam Game. In Gaming Mode it automatically defaults to the built-in
  gamepad, fullscreen native 720p (locked 60 FPS with CAS sharpening), and
  auto-detects `game/` folders on your microSD card or beside the AppImage.
- **macOS:** open the `.dmg`, drag `NCAA Football 14.app` to Applications, and
  launch it (on first launch, right-click → Open if Gatekeeper warns about an
  unsigned app).

On first run the launcher asks for your disc image (`.iso`) or an already
extracted game folder (`SELECT FOLDER`), or auto-detects an existing `game`
folder next to the executable. It then offers College Football Revamped if you
have the mod's files: one folder holding its six archives with `DLC.rar` beside
them (or the already-unpacked folder). The launcher unpacks and installs the
packages. After that it opens straight to PLAY.

Requirements: 64-bit Windows 10 or newer with a Vulkan or Direct3D 12 GPU, a
Linux distribution with glibc 2.35 or newer (Ubuntu 22.04, Debian 12,
Fedora 36, SteamOS 3.5 or anything more recent) with a Vulkan GPU, or macOS 13
(Ventura) or newer on Apple Silicon or Intel with MoltenVK/Vulkan; a processor
with SSE4.2 on x86_64.

Everything the game writes lives in `%LOCALAPPDATA%\ncaafootball14` on
Windows, `~/.local/share/ncaafootball14` on Linux, and
`~/Library/Application Support/ncaafootball14` on macOS.

## Building from source

The build needs the SDK from the `ncaa14` branch of
[awest813/rexglue-sdk](https://github.com/awest813/rexglue-sdk),
CMake 3.25 or newer, Ninja, Clang 19 or newer (Clang 18+ on macOS/Windows),
Python 3, and your own disc image. The two checkouts sit side by side.

**1. Build and install the SDK.**

```sh
git clone -b ncaa14 https://github.com/awest813/rexglue-sdk.git
cmake -S rexglue-sdk --preset linux-amd64 -DREXGLUE_ENABLE_TRACY=OFF
cmake --build rexglue-sdk/out/build/linux-amd64 --config Release --target install --parallel
```

**2. Take the game's executable from your disc.**

```sh
cd NCAAFootball14Recomp
python3 tools/extract_iso.py "NCAA Football 14 (USA).iso" game
mkdir -p assets/game && cp game/default.xex assets/game/
```

Only `default.xex` goes there, never the title update's `default.xexp`: the
update moves every address in the program, and this recompilation, like
College Football Revamped on the console, targets the disc's version
`0.0.0.2`. The disc's `default.xex` is 31,870,976 bytes, SHA-1
`f2d268ae652c92bb5650a7d9c2d227f325a409c7`.

**3. Generate the recompiled code and build the game.**

```sh
../rexglue-sdk/out/install/linux-amd64/bin/rexglue codegen ncaafootball14_manifest.toml
cmake --preset linux-amd64-release -DCMAKE_PREFIX_PATH=../rexglue-sdk/out/install/linux-amd64
cmake --build out/build/linux-amd64-release --target ncaafootball14 --parallel
```

### Windows quick-start (you only need the `.iso`)

On Windows, double-click **`tools\win_setup.bat`** (or drag your
`NCAA Football 14 (USA).iso` directly onto it). It automatically:
1. Checks your build tools and offers to install anything missing via `winget`.
2. Clones `awest813/rexglue-sdk` (`ncaa14` branch) side-by-side.
3. Auto-finds your `.iso` in `Downloads` / `Desktop` (or opens a file picker),
   extracts `default.xex`, and verifies its base-disc `0.0.0.2` SHA-1.
4. Builds the SDK, runs codegen, builds `ncaafootball14.exe`, and stages DLLs.

```bat
tools\win_setup.bat
tools\win_setup.bat "C:\path\to\NCAA Football 14 (USA).iso"
tools\win_setup.bat -Package
```

You can also run `tools\win_build_sdk.bat`, `tools\win_build_app.bat`, and
`tools\win_build_incremental.bat` individually; a portable release build passes
`-DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2` to
both, which is where the SSE4.2 requirement comes from.
`tools/release_linux.sh` builds the release AppImage inside an Ubuntu 22.04
container, `tools\release_windows.ps1` builds the Windows zip, and on macOS
`tools/mac_build_sdk.sh`, `tools/mac_build_app.sh`, and `tools/package_macos.sh`
build the SDK, app, and `.dmg` bundle (requires Xcode Command Line Tools 16+ or
Homebrew LLVM Clang 18+, `cmake`, `ninja`, and `molten-vk` / `vulkan-loader`).

## CFB Revamped Modding Tools (Xbox 360 `.AST` & `XPR2`)

The `tools/` directory includes standalone Python utilities for inspecting,
validating, and customizing installed **College Football Revamped** Xbox 360
mod files (without touching stock game files):

- `tools/cfbr_ast.py` — inspect, diff, deep-validate, extract, repack, and
  surgically patch EA `BGFA1.05` (`.AST`) archives, plus convert Xbox 360
  XG-tiled `XPR2` (`TX2D`) textures to/from standard PC `.DDS`.
- `tools/cfbr_pack.py` — inventory installed DLC uniform/helmet assets,
  export/import `*_big.ast` textures with PNG previews, install modular
  override DLC packs, and patch nested stadium/field/UI sub-archives.
- `tools/cfbr_apply_screens.py` — replace the CFB Revamped Start Menu and
  all 16 loading screens with custom 16:9 artwork framed for NCAA 14's UI.
- `tools/test_cfbr_tools.py` — standalone unit tests (`python tools/test_cfbr_tools.py`).

## Licence

BSD-3-Clause, in [LICENSE](LICENSE), together with the notices for the
ReXGlue SDK, Xenia and the Montserrat font.

## Acknowledgements

- The [ReXGlue](https://github.com/rexglue) project, whose SDK does the
  recompilation and provides the runtime this port runs on.
- [Xenia](https://xenia.jp), the Xbox 360 emulator from which the SDK's
  runtime and graphics derive.
- The [College Football Revamped](https://github.com/cfbrevamped) community,
  whose mod is the reason this port exists.
