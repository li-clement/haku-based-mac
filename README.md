<p align="center">
  <img src="docs/media/banner.png" alt="haku-based-mac" width="860">
</p>

<p align="center">
  <b>English</b> · <a href="README.zh-CN.md">简体中文</a>
</p>

<p align="center">
  <b>The original Xbox, natively on Apple Silicon macOS.</b><br>
  An Apple Silicon (<code>arm64</code>) macOS port built upon
  <a href="https://github.com/rfandango/hakuX"><b>hakuX</b></a> and inspired by
  <a href="https://github.com/crazyriddler/xbased"><b>xbased</b></a>.<br>
  Free and open source — no BIOS, MCPX ROM, or hard disk image required.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/macOS-Apple_Silicon_(arm64)-6fd12a?style=for-the-badge&labelColor=0b1a06&logo=apple&logoColor=white" alt="macOS Apple Silicon">
  <img src="https://img.shields.io/badge/CPU-FEXCore_x86--32_JIT-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="FEXCore JIT">
  <img src="https://img.shields.io/badge/Graphics-Vulkan_%2F_MoltenVK-6fd12a?style=for-the-badge&labelColor=0b1a06&logo=vulkan&logoColor=white" alt="Vulkan MoltenVK">
  <img src="https://img.shields.io/badge/Audio-MCPX_APU_%E2%86%92_CoreAudio-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="CoreAudio MCPX APU">
  <a href="COPYING"><img src="https://img.shields.io/badge/license-GPL--3.0-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="GPL-3.0"></a>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#getting-started">Getting Started</a> ·
  <a href="#building-from-source">Building</a> ·
  <a href="#tribute-and-credits">Tribute &amp; Credits</a> ·
  <a href="#license">License</a>
</p>

<table align="center">
<tr>
<td align="center">
<b>Free, Open Source, and Built in Tribute</b><br>
<sub>
Following the spirit of <a href="https://github.com/rfandango/hakuX"><b>hakuX</b></a> and
<a href="https://github.com/crazyriddler/xbased"><b>xbased</b></a>, <b>haku-based-mac</b> is completely free and
open source under GPL-3.0. If you ever paid for a repackaged build, subscription, or "unlock", ask for a refund and
build or obtain the open-source release directly here.
</sub>
</td>
</tr>
</table>

---

**haku-based-mac** brings **[hakuX](https://github.com/rfandango/hakuX)**'s QEMU-free original Xbox emulation core to **Apple Silicon macOS (`arm64`)**. It translates original Xbox x86-32 code dynamically with a patched **FEXCore** JIT across macOS's native 16 KiB host pages, reimplements over a hundred Xbox kernel exports, decodes NV2A push buffers directly into Vulkan 1.3 running over **MoltenVK (Metal)**, and emulates the **MCPX APU** (ported from **[xemu](https://xemu.app)**) via CoreAudio `AudioQueue`.

While **[hakuX](https://github.com/rfandango/hakuX)** provides the core architecture and mobile-grade efficiency, the desktop presentation, user experience mindset, and this repository's documentation pay deep homage to **[xbased](https://github.com/crazyriddler/xbased)**.

## Features

<table>
<tr>
<td width="50%" valign="top">

### Native macOS Experience
- **Self-contained `haku-based-mac.app` bundle**: Packages `haku-based-mac`, bundled dylibs, `AppIcon.icns`, and MoltenVK ICD config into a portable macOS `.app` signed ad-hoc for Apple Silicon.
- **Cocoa Native Menu Bar**: Full macOS top menu integration for *File*, *Emulation*, *Video*, and *Help* (`Cmd+O` to open images, quick save/load, pause, mute, aspect ratio, FXAA, upscaling, fullscreen).
- **Idle Splash & Drag-and-Drop**: Launches into a custom themed idle screen (`HakuBasedMacIdleView`) with radial Xbox green glow, crisp perspective grid, action buttons, and drag-and-drop booting for `.iso` and `.xiso` images.
- **Friendly `NSAlert` Diagnostics**: Clear native macOS alert dialogs for missing images, Vulkan/MoltenVK driver issues, savestate failures, or guest runtime stops.

</td>
<td width="50%" valign="top">

### Apple Silicon Core
- **FEXCore x86-32 ARM64 JIT**: Dedicated macOS compatibility patch ([`fex-macos.patch`](native/cmake/patches/fex-macos.patch)) adapting W^X JIT memory permissions, Mach/POSIX thread signal contexts, and Apple Silicon `CNTVCT` → Xbox 733 MHz `RDTSC` scaling.
- **16 KiB Host ↔ 4 KiB Guest VM**: Split-slot 16 KiB host page assembly (`vm.c`), block compaction, and `W2` write-protection page faults that respect Apple Silicon's 16 KiB page size without breaking Xbox 4 KiB semantics.
- **Iterative XDVDFS Traversal**: Stack-based preorder/inorder XDVDFS traversal with cycle-safe `visited` bitmaps — eliminates recursion depth truncation on deeply skewed third-party XISO trees (tested on 168-deep directories such as *Sega GT 2002*'s `afs/`).
- **Savestates (`.hxs`) & Verification**: Quick save/load state support plus a dedicated `haku_based_mac_smoke` M1–M4 hardware bring-up test binary and 15 HLE unit tests.

</td>
</tr>
<tr>
<td valign="top">

### Graphics & Display
- **NV2A Push-Buffer HLE on Metal**: Translates Xbox NV2A GPU commands to Vulkan 1.3 via **MoltenVK**, backed by a `CAMetalLayer` host surface.
- **`CVDisplayLink` Hardware VSync**: Locks presentation pacing directly to the macOS display refresh cadence via CoreVideo.
- **Runtime Picture Controls**:
  - **Aspect Ratio (`F6`)**: Cycle between `Auto` (follows the game's widescreen hint), `4:3`, `16:9`, and `Stretch`.
  - **Anti-Aliasing (`F7`)**: Toggle **FXAA** live without restarting.
  - **Upscaling (`F8`)**: Switch live between **Bilinear** and **SGSR** (Snapdragon Game Super Resolution).
  - **Fullscreen (`F11` / `Cmd+F`)**: Toggle borderless desktop fullscreen on the fly.

</td>
<td valign="top">

### Audio, Input & Developer CLI
- **MCPX APU on CoreAudio**: Accurate **xemu**-derived MCPX APU synthesis mixed at 48 kHz and output natively through CoreAudio `AudioQueue`.
- **SDL3 HID Gamepads & Keyboard**: Plug-and-play USB/Bluetooth controller support over SDL3 HIDAPI across Xbox controller ports, plus full Player 1 keyboard mapping out of the box.
- **`xboxrun` Headless Runner**: Command-line harness supporting automated frame captures (`capture=`, `frames=`), scripted controller input (`NC_PAD_SCRIPT`), watchdog timeouts (`NC_TIMEOUT=`), I/O & APU tracing, and guest state/memory dumps (`NC_DUMP=`).
- **HLE Persistence**: Zero external BIOS, MCPX ROM, or prebuilt HDD image required — persistent `hdd` partitions are created automatically.

</td>
</tr>
</table>

## Screenshots

<p align="center">
  <img src="docs/media/idle-screen.png" alt="haku-based-mac Idle Screen" width="780"><br>
  <sub>Native macOS desktop frontend — idle splash view with drag-and-drop &amp; Cocoa menu bar integration</sub>
</p>

<table>
<tr>
<td width="50%" align="center">
  <img src="docs/media/segagt-sega.png" alt="Sega GT 2002 SEGA Logo on Apple Silicon"><br>
  <sub><i>Sega GT 2002</i> boot logo rendered via MoltenVK on Apple Silicon</sub>
</td>
<td width="50%" align="center">
  <img src="docs/media/segagt-game.png" alt="Sega GT 2002 Title Screen on Apple Silicon"><br>
  <sub><i>Sega GT 2002</i> title screen running at 60 FPS on Apple Silicon</sub>
</td>
</tr>
</table>

## Architecture

<p align="center">
  <img src="docs/media/architecture.svg" alt="haku-based-mac Architecture" width="900">
</p>

The codebase cleanly separates platform-specific Apple Silicon plumbing from the shared emulation core:

- **macOS Frontend & Audio/Sync** (`native/app/mac_main.c`, `mac_menu.m`, `present.c`, `vsync.c`, `native/dev/apu/out.c`): Cocoa menu bar, idle view, SDL3 input, `CAMetalLayer` swapchain presentation, `CVDisplayLink` VSync, and CoreAudio `AudioQueue`.
- **16 KiB Compatibility & FEX JIT** (`native/core/vm.c`, `native/compat/`, `native/cpu/cpu.cpp`, `native/cmake/patches/fex-macos.patch`): Bridges 4 KiB Xbox guest paging onto macOS's 16 KiB `arm64` host pages and executes translated x86-32 blocks cleanly.
- **Xbox Kernel & NV2A HLE** (`native/kernel/`, `hw/xbox/hle/`): Reimplements Xbox kernel calls, XDVDFS disc reading, DSOUND synchronization, and NV2A push-buffer-to-Vulkan rendering.

## Controls

### Emulator Shortcuts

| Action | Keyboard | macOS Menu Shortcut |
|---|---|---|
| Open Xbox Disc Image (`.iso` / `.xiso`) | — | `Cmd + O` |
| Pause / Resume Emulation | `F1` | `Cmd + P` |
| Mute / Unmute Audio | `F2` | `Cmd + M` |
| Quick Save State | `F5` | `Cmd + S` |
| Load Quick State / State File | — | `Cmd + L` / Menu |
| Cycle Aspect Ratio (`Auto` / `4:3` / `16:9` / `Stretch`) | `F6` | Menu *Video › Aspect Ratio* |
| Toggle FXAA | `F7` | Menu *Video › FXAA* |
| Toggle Upscaling (`Bilinear` / `SGSR`) | `F8` | Menu *Video › Upscaling* |
| Toggle Fullscreen | `F11` | `Cmd + F` |
| Quit | `Esc` | `Cmd + Q` |

### Player 1 Default Keyboard Mapping

Physical controllers (Xbox, PlayStation, Switch Pro, MFi, or standard HID gamepads) are automatically detected on Player 1 via SDL3. When no gamepad is attached, Player 1 remains active on the keyboard:

| Xbox Control | Keyboard Key | Xbox Control | Keyboard Key |
|---|---|---|---|
| **Left Analog Stick** | `W` `A` `S` `D` | **A / B / X / Y** | `J` / `K` / `U` / `I` *(or `Z` / `X` / `C` / `V`)* |
| **D-Pad** | Arrow Keys (`↑` `↓` `←` `→`) | **White / Black** | `N` / `O` *(or `G` / `H`)* |
| **Start** | `Enter` / `Space` | **Left / Right Trigger (LT / RT)** | `Q` / `E` |
| **Back** | `Backspace` / `Tab` | **Left / Right Thumb Click** | `1` / `2` |

## Getting Started

### Requirements
- An **Apple Silicon Mac (`arm64`)** running **macOS 13 (Ventura) or newer**.
- Your own legally dumped original Xbox game images (`.iso` or `.xiso`).
- No Xbox BIOS, MCPX ROM, or pre-existing hard disk image is required.

### Running the Desktop App (`haku-based-mac.app`)
1. Open `build/mac-m2/haku-based-mac.app` (or drag it into `/Applications`).
2. Either click **Open Game Image... (`Cmd+O`)** in the idle screen, use **File › Open Game Image...** from the top menu bar, or **drag and drop** an `.iso` / `.xiso` file directly onto the window.

### Command-Line Usage (`haku-based-mac` & `xboxrun`)

Run the desktop frontend directly from terminal with optional arguments:

```bash
./build/mac-m2/haku-based-mac.app/Contents/MacOS/haku-based-mac "/path/to/game.iso" \
  aspect=auto fxaa=0 upscale=bilinear fullscreen=0 mute=0
```

Or use `xboxrun` for headless benchmarking, frame capture, and automated testing:

```bash
NC_TIMEOUT=30 ./build/mac-m2/xboxrun "/path/to/game.iso" \
  frames=300 capture=60,180,300
```

## Building from Source

### 1. Prerequisites
Install Xcode Command Line Tools, CMake (`>= 3.20`), Ninja, and the [LunarG Vulkan SDK for macOS](https://vulkan.lunarg.com/sdk/home#mac) (which provides Vulkan headers, loader, and `MoltenVK`):

```bash
xcode-select --install
brew install cmake ninja fmt
```

*(Ensure `VULKAN_SDK` is set or installed under `~/VulkanSDK/<version>/macOS`.)*

### 2. Clone Repository & Apply FEX macOS Patch

```bash
git clone -b macos-port https://github.com/li-clement/haku-based-mac.git
cd haku-based-mac

# Initialize external/fex and its required submodules
git submodule update --init external/fex
git -C external/fex submodule update --init \
  External/fmt External/range-v3 External/rpmalloc \
  External/unordered_dense External/xxhash Source/Common/cpp-optparse

# Apply the Apple Silicon / macOS compatibility patch to external/fex (idempotent)
./native/cmake/apply_fex_macos_patch.sh
```

### 3. Prepare Third-Party Sources (`NC_DEPS`)

Place the pinned third-party dependency checkouts (matching `android/README.md` revisions) inside a directory such as `build/deps`:

| Directory inside `NC_DEPS` | Component & Revision |
|---|---|
| `SDL3` | `release-3.4.18` (windowing, Metal surface & HID gamepad input) |
| `volk` | `1.4.304` |
| `glslang` | `16.1.0` |
| `spirv_reflect` | `vulkan-sdk-1.4.328.0` |
| `vma` | `v3.3.0` |
| `libslirp` | `4.7.0` (`26be815b`) |
| `root/subprojects/nv2a_vsh_cpu` | `561fe80` |

### 4. Configure, Build & Package `haku-based-mac.app`

```bash
cmake -S native -B build/mac-m2 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DNC_DEPS="$PWD/build/deps" \
  -DHAKU_BASED_MAC_BUILD_MAC_APP=ON \
  -DHAKU_BASED_MAC_BUILD_MAC_SMOKE=ON

cmake --build build/mac-m2 --target xboxrun haku_based_mac_smoke haku_based_mac_app -j
```

This produces `build/mac-m2/xboxrun`, `build/mac-m2/haku_based_mac_smoke`, and the self-contained application bundle `build/mac-m2/haku-based-mac.app`.

### 5. Run Verification Tests

```bash
# macOS M1–M4 smoke suite (threads, 16 KiB VM, FEXCore JIT, MoltenVK, CVDisplayLink)
./build/mac-m2/haku_based_mac_smoke

# Host HLE unit tests (15/15)
cmake -S tests/hle -B build/hle-tests -G Ninja
cmake --build build/hle-tests -j
ctest --test-dir build/hle-tests --output-on-failure
```

## Tribute and Credits

This port stands on the shoulders of two remarkable original Xbox emulation projects — we extend our deepest respect and gratitude to both:

- **[hakuX](https://github.com/rfandango/hakuX)** by **[rfandango](https://github.com/rfandango)** — The direct upstream foundation of this repository. `hakuX` pioneered the QEMU-free original Xbox architecture combining FEXCore JIT execution, native kernel reimplementation, and NV2A push-buffer-to-Vulkan HLE rendering. Every emulation primitive in `haku-based-mac` exists thanks to `hakuX`.
- **[xbased](https://github.com/crazyriddler/xbased)** by **[crazyriddler](https://github.com/crazyriddler)** — An extraordinary desktop original Xbox emulator whose polish, feature vision, user-centric presentation, and clear project documentation inspired this macOS port and its README design.

Additional upstream & open-source acknowledgments:

- **[xemu](https://xemu.app)** — Source of the MCPX APU audio emulation and invaluable hardware documentation.
- **[FEX-Emu](https://fex-emu.com)** — The ARM64 x86 JIT engine (`rfandango/FEX`, `hakuX` branch) powering guest code translation on Apple Silicon.
- **[MoltenVK](https://github.com/KhronosGroup/MoltenVK)** & **LunarG Vulkan SDK** — Bridging the Vulkan 1.3 HLE renderer seamlessly onto Apple Metal.
- **[SDL3](https://libsdl.org)**, **libslirp**, **volk**, **glslang**, **SPIRV-Reflect**, **Vulkan Memory Allocator (VMA)**, and all contributors listed in [`LICENSE`](LICENSE) and [`licenses/`](licenses/).

## License

**haku-based-mac** is free software licensed under the **GNU General Public License, version 3 or later** ([`COPYING`](COPYING)). Anyone who distributes it, or a work based on it, must make the complete corresponding source code available under the same license. Code ported from `xemu` (MCPX APU) and third-party libraries retain their respective licenses as documented in [`LICENSE`](LICENSE) and [`licenses/`](licenses/).

---

<p align="center">
  <sub>haku-based-mac is not affiliated with or endorsed by Microsoft Corporation. Xbox is a trademark of Microsoft Corporation. All game titles, trademarks, and captured frames belong to their respective copyright owners.</sub>
</p>
