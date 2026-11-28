# PRIME 进度

## M0：基础运行环境 — 完成（2026-11-28）

| plan.md 条目 | 实现 |
|---|---|
| clang/lld 工具链 | `cmake/uefi.cmake` + `toolchain-uefi-{x64,aa64}.cmake`，CMake preset，`scripts/build.ps1`（自动使用 VS 自带的 LLVM 22 / CMake / Ninja） |
| libc shim | `libc/`：mem\*、str\*、qsort、bsearch、strto\*、snprintf 系列、setjmp/longjmp（x64 MS ABI / AArch64）、malloc（AllocatePool，16 字节对齐）、ConOut 输出 |
| UEFI 平台层 | `platform/uefi/`：入口、看门狗关闭、时钟（Timestamp 协议 → TSC/CNTVCT）、ESP 文件读取（相对镜像所在目录）、键盘（TextInputEx → TextInput 回退）、GOP 模式选择、指针设备 |
| SDL3 平台层 | `platform/sdl/`：自写 SDL3 显示驱动（LVGL 自带的 SDL 驱动只支持 SDL2）、键盘翻译、鼠标 |
| 自研 LVGL indev | `platform/common/prime_indev.c`：平台键事件 → keymap → IME hook → LV_KEY / UTF-8 |
| 逻辑动作与 F 键映射 | `include/prime_types.h`、`core/keymap.c`、`data/layouts/{ansi,jis109}.ini`，`[keymap.uefi]` 覆盖段 |
| Unifont 加载器 | `tools/fontgen/fontgen.py` 生成 `unifont*.bin`；`widgets/font/prime_unifont.c` 实现 `lv_font_t`，整数倍放大，组合字符 |
| Keyboard Inspector | `apps/keyinspect/` |

### 验证

- 主机单元测试 `tests/test_core.c`：285 项全部通过（libc shim 改名后在主机上测试；setjmp/longjmp 在 Windows x64 主机上测试，ABI 与 UEFI x64 相同）。
- QEMU x64（q35 + OVMF + vmware-svga + USB 键盘）：Keyboard Inspector 正常运行，F6–F12、PageUp/Down、Esc、Ctrl+K/L、Shift+←、数字键映射正确，字体切换和 Ctrl+Q 退出正常。
- QEMU AArch64（virt + AAVMF + virtio-gpu + xHCI 键盘）：同上。
- SDL3 桌面版（Windows）：以合成按键验证同样的映射。

### OVMF 键盘实测（plan.md §12「Firmware 键盘」）

- OVMF 的 USB 键盘驱动置位 `EFI_SHIFT_STATE_VALID`，KeyToggleState 为 `0xC0`。
- Ctrl+K 上报为 `'k'` 加 Ctrl 位，而不是 0x0B 控制码；两种形式都会映射到 `segment_shrink`。
- Shift+1 上报为 `'!'`，不带 Shift 位。keymap 对非字母字符忽略 Shift。
- QEMU 的 GTK 窗口会抢占 F10（见 plan.md §7.2）；无界面测试（`tools/qemu/qemu_smoke.py`）不受影响。

### 与 plan.md 的差异 / 实现决定

- `ref/lvgl` 是 master（v10 开发版）：通用 flag API 已删除（使用 `lv_obj_set_clickable` 等），并使用 `LV_COLOR_FORMAT_DEFAULT`。`lvgl.h` 在 `LV_USE_UEFI` 时会同时包含 gnu-efi 的 `<efi.h>`，所以用 `platform/uefi/efi.h` 转发到 EDK2 头文件。
- 新增目录：`config/`（lv_conf.h，只写覆盖项）、`platform/common/`、`cmake/`、`scripts/`、`tools/qemu/`。
- fontgen 用 Python 实现。格式在 `widgets/font/prime_unifont_format.h` 中定义，加载器做完整的边界检查。
- EFI 镜像以 `/base:0` 链接：ImageBase 高于 1 MiB 时，EDK2 会先尝试在该地址加载，失败后打印 `ConvertPages: failed`。
- CMake 在 Windows 主机上不会为 clang 输出 `--target`，所以工具链文件在编译和链接参数中显式传递目标三元组。
- UEFI 下进入图形模式后，日志只写入内存环形缓冲区（写到 ConOut 会覆盖 GOP 画面）。致命错误会恢复文本控制台并打印日志尾部。
- UEFI libc 没有 `sscanf`，`printf` 不支持浮点。

### 未完成 / 已知限制

- `EFI_SIMPLE_TEXT_INPUT_PROTOCOL` 回退路径和 `EFI_SHIFT_STATE_VALID` 未置位的情况只有单元测试覆盖，尚未在实际固件上验证（OVMF 两者都支持）。实机测试留到 M8。
- SDL 下的日文键：Zenkaku 在 Windows JIS 布局中按「GRAVE 且不产生字符」识别，尚未在实际 JIS 键盘上验证。
- Linux SDL 构建尚未测试。
- 尚无 LICENSE 文件（许可证待定，源码已标注 SPDX MPL-2.0）。
- 尚无 CI（M8）。

## 下一步：M1 IME Core + 五笔

dictgen / dicttool、Dictionary、Table Engine、Context，以及命令行测试 harness。
