<p align="center">
  <img src="docs/media/banner.png" alt="haku-based-mac" width="860">
</p>

<p align="center">
  <a href="README.md">English</a> · <b>简体中文</b>
</p>

<p align="center">
  <b>在 Apple Silicon macOS 上原生畅玩初代 Xbox。</b><br>
  基于 <a href="https://github.com/rfandango/hakuX"><b>hakuX</b></a> 移植打造，并深受
  <a href="https://github.com/crazyriddler/xbased"><b>xbased</b></a> 启发的 macOS (<code>arm64</code>) 原生模拟器。<br>
  完全开源免费 —— 无需 BIOS、MCPX ROM 或硬盘镜像即可直接启动。
</p>

<p align="center">
  <img src="https://img.shields.io/badge/macOS-Apple_Silicon_(arm64)-6fd12a?style=for-the-badge&labelColor=0b1a06&logo=apple&logoColor=white" alt="macOS Apple Silicon">
  <img src="https://img.shields.io/badge/CPU-FEXCore_x86--32_JIT-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="FEXCore JIT">
  <img src="https://img.shields.io/badge/Graphics-Vulkan_%2F_MoltenVK-6fd12a?style=for-the-badge&labelColor=0b1a06&logo=vulkan&logoColor=white" alt="Vulkan MoltenVK">
  <img src="https://img.shields.io/badge/Audio-MCPX_APU_%E2%86%92_CoreAudio-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="CoreAudio MCPX APU">
  <a href="COPYING"><img src="https://img.shields.io/badge/license-GPL--3.0-6fd12a?style=for-the-badge&labelColor=0b1a06" alt="GPL-3.0"></a>
</p>

<p align="center">
  <a href="#功能特性">功能特性</a> ·
  <a href="#实机截图">实机截图</a> ·
  <a href="#系统架构">系统架构</a> ·
  <a href="#控制与快捷键">控制与快捷键</a> ·
  <a href="#快速上手">快速上手</a> ·
  <a href="#从源码构建">从源码构建</a> ·
  <a href="#致敬与鸣谢">致敬与鸣谢</a> ·
  <a href="#开源许可">开源许可</a>
</p>

<table align="center">
<tr>
<td align="center">
<b>永久免费、开源共享、致敬经典</b><br>
<sub>
秉承 <a href="https://github.com/rfandango/hakuX"><b>hakuX</b></a> 与
<a href="https://github.com/crazyriddler/xbased"><b>xbased</b></a> 的开源精神，<b>haku-based-mac</b> 依据 GPL-3.0
协议永久免费并开放全部源代码。如果您曾为任何第三方二次打包版本、订阅或所谓“付费解锁”支付过费用，
请立即向售卖方申请退款，并在本仓库免费获取或自行构建完整版本。
</sub>
</td>
</tr>
</table>

---

**haku-based-mac** 将 **[hakuX](https://github.com/rfandango/hakuX)** 无 QEMU 依赖的初代 Xbox 高性能模拟核心完整带到 **Apple Silicon macOS (`arm64`)** 平台。核心通过经过 macOS 深度适配的 **FEXCore** JIT 在原生 16 KiB 宿主页上动态转译 Xbox x86-32 指令，原生重实现百余项 Xbox 内核导出接口，将 NV2A Push-Buffer 高层渲染（HLE）直接翻译为运行在 **MoltenVK (Metal)** 之上的 Vulkan 1.3 指令，并借助 CoreAudio `AudioQueue` 输出移植自 **[xemu](https://xemu.app)** 的 **MCPX APU** 高精度音频。

在工程上，**[hakuX](https://github.com/rfandango/hakuX)** 为本项目奠定了全部模拟内核与移动端级能效架构；而在桌面端体验设计、打磨理念与文档呈现上，本项目向标杆之作 **[xbased](https://github.com/crazyriddler/xbased)** 致以最深切的敬意。

## 功能特性

<table>
<tr>
<td width="50%" valign="top">

### 原生 macOS 桌面体验
- **独立可分发 `haku-based-mac.app` 应用包**：将 `haku-based-mac`、非系统动态库、高清 `AppIcon.icns` 与 `MoltenVK` ICD 配置封装为标准 Apple Silicon 应用包并自动完成本地签名。
- **Cocoa 原生顶部菜单栏**：完整集成 *文件*、*模拟*、*画面*、*帮助* 四大菜单（支持 `Cmd+O` 打开镜像、即时存档/读档、暂停、静音、显示比例、FXAA、上采样算法及全屏切换）。
- **自定义待机贴图与拖放启动**：启动即进入主机风格渐变网格待机界面（`HakuBasedMacIdleView`），支持按钮快捷引导，并可直接将 `.iso` / `.xiso` 拖入窗口一键引导游戏。
- **原生 `NSAlert` 友好诊断弹窗**：针对镜像损坏、Vulkan/MoltenVK 驱动异常、读档失败或客户机异常中止提供清晰的中文报错弹窗。

</td>
<td width="50%" valign="top">

### Apple Silicon 核心适配
- **FEXCore x86-32 ARM64 JIT**：配套专属 macOS 适配补丁（[`fex-macos.patch`](native/cmake/patches/fex-macos.patch)），完整解决 W^X 内存权限、Mach/POSIX 信号上下文以及 Apple Silicon `CNTVCT` 到 Xbox 733 MHz `RDTSC` 时钟校准问题。
- **16 KiB 宿主页 ↔ 4 KiB 客户页 VM**：实现 16 KiB 分槽物理内存拼装（`vm.c`）、块级物理紧缩迁移及 `W2` 写保护页故障协同，在不破坏 Xbox 4 KiB 页语义的前提下原生运行于 M 系列芯片。
- **无深度截断迭代式 XDVDFS**：将目录检索与枚举升级为显式动态栈 + `visited` 位图防环，彻底修复深层退化二叉树截断 Bug（已验证正常加载如《Sega GT 2002》深度达 168 层的 `afs/` 目录）。
- **即时存档（`.hxs`）与验证套件**：支持快捷存档/读档，内置覆盖 M1–M4 底层能力的 `haku_based_mac_smoke` 冒烟程序及 15 项宿主 HLE 单元测试。

</td>
</tr>
<tr>
<td valign="top">

### 图形渲染与显示控制
- **NV2A Push-Buffer HLE + Metal**：借助 **MoltenVK** 将 NV2A 高层图形渲染管道无缝映射到 Apple GPU Metal 后端与 `CAMetalLayer`。
- **`CVDisplayLink` 硬件垂直同步**：直接锁定 CoreVideo 显示器刷新节拍，实现低抖动、稳定跟帧呈现。
- **运行时实时画质调节**：
  - **显示比例（`F6`）**：在 `Auto`（自适应游戏宽屏标志）、`4:3`、`16:9` 与 `Stretch` 间实时切换。
  - **抗锯齿（`F7`）**：无需重启即时开启/关闭 **FXAA**。
  - **上采样算法（`F8`）**：在 **Bilinear** 与 **SGSR**（Snapdragon Game Super Resolution）间实时切换。
  - **全屏模式（`F11` / `Cmd+F`）**：一键切换无边框桌面全屏。

</td>
<td valign="top">

### 音频、输入与开发者 CLI
- **MCPX APU → CoreAudio 输出**：完整保留源自 **xemu** 的 MCPX APU 混音与声学模型，以 48 kHz 原生接驳 macOS `AudioQueue`。
- **SDL3 HID 手柄与默认键盘映射**：支持各类 USB / 蓝牙手柄即插即用；未接入物理手柄时自动启用 Player 1 完整键盘映射方案。
- **`xboxrun` 无头命令行调试器**：支持指定帧抓帧（`capture=`、`frames=`）、手柄输入脚本（`NC_PAD_SCRIPT`）、超时保护（`NC_TIMEOUT=`）、IO/APU 追踪及内存/汇编转储（`NC_DUMP=`）。
- **零外部 BIOS 依赖**：无需寻找 BIOS、MCPX ROM 或预制硬盘镜像，虚拟 `hdd` 分区按需自动初始化。

</td>
</tr>
</table>

## 实机截图

<p align="center">
  <img src="docs/media/idle-screen.png" alt="haku-based-mac 待机启动界面" width="780"><br>
  <sub>macOS 原生桌面端 —— 带主机风格网格待机背景、快捷按钮与拖放启动支持</sub>
</p>

<table>
<tr>
<td width="50%" align="center">
  <img src="docs/media/segagt-sega.png" alt="Sega GT 2002 启动 Logo"><br>
  <sub>《Sega GT 2002》开机 Logo —— MoltenVK (Apple Silicon) 实机渲染</sub>
</td>
<td width="50%" align="center">
  <img src="docs/media/segagt-game.png" alt="Sega GT 2002 标题画面"><br>
  <sub>《Sega GT 2002》标题界面 —— 在 Apple Silicon 上稳定 60 FPS 运行</sub>
</td>
</tr>
</table>

## 系统架构

<p align="center">
  <img src="docs/media/architecture-zh.svg" alt="haku-based-mac 系统架构" width="900">
</p>

仓库清晰划分了 macOS 平台专属适配层与共享模拟核心：

- **macOS 桌面前端与音视频同步**（`native/app/mac_main.c`、`mac_menu.m`、`present.c`、`vsync.c`、`native/dev/apu/out.c`）：负责 Cocoa 菜单与弹窗、待机视图、SDL3 窗口与手柄接入、`CAMetalLayer` 呈递、`CVDisplayLink` 硬件垂直同步以及 CoreAudio 音频队列。
- **16 KiB 兼容层与 FEXCore JIT**（`native/core/vm.c`、`native/compat/`、`native/cpu/cpu.cpp`、`native/cmake/patches/fex-macos.patch`）：将 Xbox 4 KiB 虚拟分页桥接至 Apple Silicon 原生 16 KiB 宿主页并安全高效地执行 x86-32 转译代码。
- **Xbox 内核与 NV2A HLE**（`native/kernel/`、`hw/xbox/hle/`）：负责 Xbox 内核系统调用模拟、XDVDFS 光盘镜像读写、DirectSound 同步及 NV2A Push-Buffer 到 Vulkan 的翻译渲染。

## 控制与快捷键

### 模拟器快捷键

| 功能 | 键盘快捷键 | macOS 菜单栏快捷键 |
|---|---|---|
| 打开游戏镜像（`.iso` / `.xiso`） | — | `Cmd + O` |
| 暂停 / 恢复模拟 | `F1` | `Cmd + P` |
| 静音 / 取消静音 | `F2` | `Cmd + M` |
| 快速保存即时存档 | `F5` | `Cmd + S` |
| 读取快速存档 / 存档文件 | — | `Cmd + L` / 菜单 |
| 切换显示比例（`Auto` / `4:3` / `16:9` / `Stretch`） | `F6` | 菜单 *画面 › 显示比例* |
| 开关 FXAA 抗锯齿 | `F7` | 菜单 *画面 › FXAA 抗锯齿* |
| 切换上采样算法（`Bilinear` / `SGSR`） | `F8` | 菜单 *画面 › 上采样算法* |
| 切换全屏显示 | `F11` | `Cmd + F` |
| 退出模拟器 | `Esc` | `Cmd + Q` |

### Player 1 默认键盘映射

接入物理手柄（Xbox / PlayStation / Switch Pro / MFi 及标准 HID 手柄）后会自动绑定为对应玩家输入；未连接手柄时 Player 1 默认支持完整键盘映射：

| Xbox 手柄按键 | 对应键盘按键 | Xbox 手柄按键 | 对应键盘按键 |
|---|---|---|---|
| **左摇杆** | `W` `A` `S` `D` | **A / B / X / Y** | `J` / `K` / `U` / `I` *（或 `Z` / `X` / `C` / `V`）* |
| **十字键 (D-Pad)** | 方向键（`↑` `↓` `←` `→`） | **White / Black** | `N` / `O` *（或 `G` / `H`）* |
| **Start** | `Enter` / `Space` | **左 / 右扳机 (LT / RT)** | `Q` / `E` |
| **Back** | `Backspace` / `Tab` | **左 / 右摇杆按下** | `1` / `2` |

## 快速上手

### 运行环境要求
- 搭载 **Apple Silicon（`arm64`）** 芯片的 Mac，系统版本为 **macOS 13 (Ventura) 或更高**。
- 您自己合法备份的初代 Xbox 游戏镜像（`.iso` 或 `.xiso`）。
- 无需配置 Xbox BIOS、MCPX ROM 或硬盘镜像文件。

### 启动桌面应用（`haku-based-mac.app`）
1. 双击打开 `build/mac-m2/haku-based-mac.app`（或将其拖入 `/Applications` 目录）。
2. 在待机界面点击 **打开游戏镜像...（`Cmd+O`）**、通过顶部菜单栏 **文件 › 打开游戏镜像...**，或者**直接将 `.iso` / `.xiso` 拖入窗口**即可引导游戏。

### 命令行运行（`haku-based-mac` 与 `xboxrun`）

在终端中以指定渲染参数直接启动桌面前端：

```bash
./build/mac-m2/haku-based-mac.app/Contents/MacOS/haku-based-mac "/path/to/game.iso" \
  aspect=auto fxaa=0 upscale=bilinear fullscreen=0 mute=0
```

或使用 `xboxrun` 进行无界面自动化测试、批量抓帧与性能分析：

```bash
NC_TIMEOUT=30 ./build/mac-m2/xboxrun "/path/to/game.iso" \
  frames=300 capture=60,180,300
```

## 从源码构建

### 1. 安装基础工具链
安装 Xcode Command Line Tools、CMake（`>= 3.20`）、Ninja 以及 [LunarG Vulkan SDK for macOS](https://vulkan.lunarg.com/sdk/home#mac)（提供 Vulkan 头文件、Loader 与 `MoltenVK`）：

```bash
xcode-select --install
brew install cmake ninja fmt
```

*（请确保 `VULKAN_SDK` 环境变量已设置，或 Vulkan SDK 安装在 `~/VulkanSDK/<version>/macOS` 默认路径下。）*

### 2. 克隆代码并应用 FEX macOS 补丁

```bash
git clone -b macos-port https://github.com/li-clement/haku-based-mac.git
cd haku-based-mac

# 初始化 external/fex 及其必需子模块
git submodule update --init external/fex
git -C external/fex submodule update --init \
  External/fmt External/range-v3 External/rpmalloc \
  External/unordered_dense External/xxhash Source/Common/cpp-optparse

# 为 external/fex 应用 Apple Silicon / macOS 适配补丁（脚本幂等可重复运行）
./native/cmake/apply_fex_macos_patch.sh
```

### 3. 准备第三方源码依赖（`NC_DEPS`）

参照 `android/README.md` 锁定版本，将以下第三方源码库检出至同一目录（例如 `build/deps`）：

| `NC_DEPS` 下的目录名 | 组件及锁定版本 |
|---|---|
| `SDL3` | `release-3.4.18`（窗口管理、Metal 视图与 HID 手柄输入） |
| `volk` | `1.4.304` |
| `glslang` | `16.1.0` |
| `spirv_reflect` | `vulkan-sdk-1.4.328.0` |
| `vma` | `v3.3.0` |
| `libslirp` | `4.7.0`（`26be815b`） |
| `root/subprojects/nv2a_vsh_cpu` | `561fe80` |

### 4. 配置、编译并打包 `haku-based-mac.app`

```bash
cmake -S native -B build/mac-m2 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DNC_DEPS="$PWD/build/deps" \
  -DHAKU_BASED_MAC_BUILD_MAC_APP=ON \
  -DHAKU_BASED_MAC_BUILD_MAC_SMOKE=ON

cmake --build build/mac-m2 --target xboxrun haku_based_mac_smoke haku_based_mac_app -j
```

构建完成后将在 `build/mac-m2/` 下生成 `xboxrun`、`haku_based_mac_smoke` 与独立应用包 `haku-based-mac.app`。

### 5. 运行验证测试

```bash
# 运行 macOS M1–M4 冒烟测试（线程定时、16 KiB 虚拟内存、FEXCore JIT、MoltenVK、CVDisplayLink）
./build/mac-m2/haku_based_mac_smoke

# 运行宿主侧 HLE 单元测试（15/15）
cmake -S tests/hle -B build/hle-tests -G Ninja
cmake --build build/hle-tests -j
ctest --test-dir build/hle-tests --output-on-failure
```

## 致敬与鸣谢

本项目站在两位初代 Xbox 模拟领域先驱者的肩膀之上，特此向以下两个伟大项目致以最诚挚的敬意与感谢：

- **[hakuX](https://github.com/rfandango/hakuX)**（作者 **[rfandango](https://github.com/rfandango)**）—— 本仓库最直接的上游基石。`hakuX` 首创性地将 FEXCore JIT、原生 Xbox 内核重实现与 NV2A Push-Buffer → Vulkan HLE 渲染融为一体，使不依赖 QEMU 的高性能初代 Xbox 模拟成为现实。`haku-based-mac` 的每一项底层能力均源自 `hakuX`。
- **[xbased](https://github.com/crazyriddler/xbased)**（作者 **[crazyriddler](https://github.com/crazyriddler)**）—— 一款极具工匠精神的桌面端初代 Xbox 模拟器。其流畅优雅的主机级桌面交互、详尽的兼容度与功能打磨理念，以及清晰富有温度的项目文档范式，直接启发了本项目桌面化方向与本文档的设计。

同时衷心感谢以下开源项目与上游生态：

- **[xemu](https://xemu.app)** —— 提供了高精度 MCPX APU 音频模拟代码及宝贵的硬件研究资料。
- **[FEX-Emu](https://fex-emu.com)** —— 基于 ARM64 的高性能 x86 JIT 引擎（`rfandango/FEX` 的 `hakuX` 分支），让初代 Xbox x86 代码得以在 Apple Silicon 上全速运行。
- **[MoltenVK](https://github.com/KhronosGroup/MoltenVK)** 与 **LunarG Vulkan SDK** —— 让本项目的 Vulkan 1.3 HLE 渲染器能够平滑落到 Apple Metal 硬件管线之上。
- **[SDL3](https://libsdl.org)**、**libslirp**、**volk**、**glslang**、**SPIRV-Reflect**、**Vulkan Memory Allocator (VMA)**，以及 [`LICENSE`](LICENSE) 与 [`licenses/`](licenses/) 中列出的全部开源贡献者。

## 开源许可

**haku-based-mac** 是自由软件，遵循 **GNU General Public License v3.0 或更新版本**（详见 [`COPYING`](COPYING)）分发。任何分发本软件或其衍生作品的个人或组织，均必须在相同许可协议下公开完整对应的源代码。移植自 `xemu`（MCPX APU）的部分以及第三方组件各自保留其原始许可声明，详见 [`LICENSE`](LICENSE) 与 [`licenses/`](licenses/)。

---

<p align="center">
  <sub>haku-based-mac 与 Microsoft Corporation 没有任何关联，亦未获得其任何背书。Xbox 为 Microsoft Corporation 的注册商标。文中展示的游戏名称、商标与实机截屏版权均归各自原版权所有者所有。</sub>
</p>
