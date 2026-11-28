# PRIME — PRe-boot Input MEthod

面向 UEFI Preboot 环境的轻量、可移植、多语言输入法引擎（C 语言，完全离线）。同时可在 Windows / Linux 下通过 SDL3 运行和测试。

设计与路线图见 [plan.md](plan.md)，当前进度见 [progress.md](progress.md)。

## 当前状态

M0（基础运行环境）已完成：clang/lld UEFI 工具链、libc shim、UEFI 与 SDL3 平台层、自研 LVGL 键盘 indev、逻辑动作与 F 键映射、Unifont 加载器、Keyboard Inspector。

## 目录

```
include/          公共头文件（prime.h、键事件 / 逻辑动作 / keymap / INI / UTF-8）
core/             IME Core（libprime.a）：keymap、INI 解析、UTF-8
libc/             UEFI 精简 libc shim（mem*/str*/qsort/strto*/snprintf/setjmp/malloc）
platform/         平台抽象：common（LVGL indev、日志、主循环）、uefi、sdl
widgets/font/     Unifont 加载器（lv_font_t）及 unifont*.bin 格式定义
apps/keyinspect/  Keyboard Inspector
config/           lv_conf.h（只写覆盖项）
data/             prime.ini、layouts/*.ini
tools/fontgen/    Unifont .hex → unifont*.bin
tools/qemu/       QEMU/OVMF 冒烟测试脚本
tests/            主机单元测试
cmake/            UEFI 工具链文件、LVGL 构建
```

`ref/`（上游源码：LVGL、EDK2、SDL、Unifont、Mozc、Rime…）和 `qemu/`（QEMU、OVMF、ESP）不入库，布局见 plan.md §5.1、§5.4。

## 构建

需要：clang / lld-link / llvm-ar（LLVM ≥ 17）、CMake ≥ 3.21、Ninja、Python 3。Windows 上可直接使用 Visual Studio 自带的 LLVM、CMake 和 Ninja，`scripts/build.ps1` 会通过 vswhere 自动找到它们：

```powershell
scripts/build.ps1 uefi-x64 -Deploy   # EFI 镜像 → build/uefi-x64/stage，并复制到 qemu/uefi/EFI/PRIME
```

```powershell
scripts/build.ps1 uefi-aa64          # AArch64
```

```powershell
scripts/build.ps1 sdl -Test          # 桌面 SDL3 版本 + 单元测试
```

工具已在 PATH 中时也可以直接使用 preset：`cmake --preset uefi-x64`、`cmake --build --preset uefi-x64`、`ctest --preset sdl`。

每个构建都会生成与 ESP 上 `EFI\PRIME\` 结构相同的 `build/<preset>/stage/`：

```
KeyInspector.efi      (SDL 版本为 keyinspect.exe)
prime.ini
layouts/ansi.ini, jis109.ini
fonts/unifont.bin, unifont_jp.bin
licenses/
```

## 运行

**QEMU**：`scripts/build.ps1 uefi-x64 -Deploy` 后运行 `qemu/run_qemu.bat`，在 UEFI Shell 中执行：

```
fs0:\EFI\PRIME\KeyInspector.efi
```

**自动冒烟测试**（无界面运行，发送按键并截图到 `build/qemu-smoke/`）：

```powershell
python tools/qemu/qemu_smoke.py --arch x64 --steps "wait:25;key:f12;key:ctrl-k;type:hello;shot:inspector;key:ctrl-q;wait:3"
```

**桌面**：`build/sdl/stage/keyinspect.exe [--size 1280x800] [--zoom 2]`。桌面版不启用系统输入法（不调用 `SDL_StartTextInput`），PRIME 看到的是原始按键，与 UEFI 下一致。

## Keyboard Inspector

显示固件（或 SDL）上报的原始按键数据、PRIME 规范化后的键事件，以及 keymap 映射出的逻辑动作，用于排查固件键盘兼容性（plan.md §7.1）。

| 按键 | 功能 |
|---|---|
| F12 | IME 开关（这里只切换状态指示） |
| F2 | 切换 `unifont.bin` / `unifont_jp.bin` |
| Ctrl+Q | 退出 |

其余按键原样交给底部的文本框。

## 许可证

代码拟采用 MPL-2.0（见 plan.md §5.3，待定）。词典、码表、字体等数据作为独立文件分发，各自保留上游许可证；`unifont*.bin` 以 SIL OFL-1.1 分发，许可证随部署目录 `licenses/` 提供。
