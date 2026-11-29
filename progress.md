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

## M1：IME Core + 五笔 — 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| 词典格式 | `include/prime_dict_format.h`：Magic / Version / Byte Order、节表、相对偏移、8 字节对齐；INFO（上游、版本、许可证）、ALPH（键字母表 → 标签）、TRIE（双数组）、LINK（子节点 / 兄弟链）、KIDX、ENTR、STRS（去重 UTF-8）；整文件 CRC-32 |
| Dictionary / Trie | `core/dictionary.c`（打开与完整校验、CRC-32 用 16 项常量表）、`core/trie.c`（精确查找、沿 LINK 链的前缀遍历、由 check 反推键串），所有 Trie 访问做边界检查 |
| dictgen | `tools/dictgen/dictgen.py rime-table`：解析 Rime 表格词典，权重 → 代价（500 × −ln p，与 Mozc 同尺度），INFO 中记录上游项目、版本、commit、许可证 |
| dicttool | `tools/dicttool/`：`dictbuild.c` 构建双数组（空闲链表找 base），与运行时共用头文件和读取代码，写出后用运行时代码自检每个键；CLI `build / info / lookup / predict / bench` |
| Context | `include/prime_ime.h`、`core/context.c`、`core/candidate.c`：Engine（共享方法与词典，宿主回调分配内存和读文件）与 Context（独立输入状态）；覆盖 plan.md §6 的 EnumMethods … Reset 各操作 |
| Table Engine | `engines/table/table.c`：编码查找、前缀补全（按代价取前 N 个、去重、提示剩余编码）、候选排序 / 分页 / 选择、四码唯一自动上屏、顶字上屏、`-` `=` 翻页 |
| 标点 | `core/punct.c`：方法文件 `[punct]` 段（成对引号交替），数字后的 `. , :` 保持半角 |
| 五笔86 | `methods/wubi/wubi86.ini`；rime-wubi `wubi86.dict.yaml` → `dict/wubi86.dict`（99080 个键、136916 条、4.3 MB） |
| 测试 harness | `tests/harness/harness.c`：按键序列 → 输出 / preedit / 候选，`tests/harness/wubi86.txt` 38 条回归用例，由 ctest 运行 |

### 验证

- 主机单元测试 20873 项全部通过（新增 `tests/test_ime.c`：词典构建与查询、截断 / 校验和 / 3000 轮随机位翻转、随机键集上的前缀遍历与暴力结果比对（20 / 254 / 410 / 3000 个符号，覆盖 8 位和 16 位 LINK）、Engine / Context API、Table Engine 行为、宿主文件加载、内存泄漏计数）。
- harness：五笔86 回归用例 38 条全部通过。
- UEFI x64 / AArch64 构建无警告。Keyboard Inspector 接入了 IME，在 QEMU 中实测：
  - 词典从 ESP（vvfat）读取并做 CRC 校验：x64 76 ms（未加 LINK 段时 69 ms），AArch64 105 ms（未加 LINK 段时 103 ms）；桌面 16 ms。
  - `wq␣` → 你，`wqvb` + 顶字 → 你好，`khlg` → 中国，`ggll` 四码唯一自动上屏，`,` `.` → `，` `。`，PageDown 翻页，补全候选显示剩余编码。

### 与 plan.md 的差异 / 实现决定

- 新增部署目录 `methods/<id>.ini`：输入法配置（名称、引擎、词典、页大小、引擎选项、标点）与词典分开，改配置不需要重建词典。`prime.ini` 新增 `[ime]` 段（`methods`、`enabled`、`verify_checksum`）。
- 新增 `include/prime_ime.h`（进程内 API，M5 的 Protocol 对其做 ABI 封装）、`include/prime_dict.h`、`core/prime_internal.h`（引擎类接口）、`core/punct.c`。
- 键的字母表映射为稠密标签（标签 0 表示键结束），这样同一格式可用于 M3 的音节 ID 和 M4 的假名。词条固定部分 8 字节（文本偏移、代价、长度），日语可在其后追加 lid / rid（ENTR 的元素大小由节头给出）。
- 代价为 uint16，没有权重的词条取全表最差代价 + 500。
- 前缀遍历最初对每个节点逐个探测字母表中的所有标签，字母表大时很慢。格式 v2 增加 LINK 段：每个 Trie 单元记录最小子标签和下一个兄弟标签（都是标签 + 1，0 表示没有）。字母表不超过 254 个符号时用 8 位，否则用 16 位，字母表上限因此改为 65534。遍历时只沿链走真实存在的子节点；兄弟标签必须递增、子节点必须通过 check 检验，因此损坏的文件也不会导致死循环。`dicttool bench`（Release，桌面）测得：

  | 词典 | 全树遍历 v1 → v2 | 单字符前缀平均 v1 → v2 | 文件大小 v1 → v2 |
  |---|---|---|---|
  | wubi86（26 个符号） | 39.7 → 5.9 ns/键 | 0.148 → 0.023 ms | 3.84 → 4.25 MB |
  | 合成词典（410 个符号，模拟拼音音节，30 万键） | 1209 → 15.1 ns/键 | 0.850 → 0.011 ms | 13.3 → 16.9 MB |
- 补全候选排在精确匹配之后，默认最多 30 个，与精确匹配同字的不重复出现。
- 空码时：空格清空输入，回车或标点提交原始编码。
- 「IME 关」即 ASCII / Direct 模式，没有单独的 direct 输入法；关闭时提交原始编码。
- `.gitignore` 改为只忽略根目录下的 `ref/`、`qemu/`、`build/`（原写法把 `tools/qemu/qemu_smoke.py` 也忽略了，本次一并入库）。

### 未完成 / 已知限制

- 用户词典、词频学习和造词（rime-wubi 的 `stem` 列、encoder 规则）未实现。
- Table Engine 不支持通配键（rime-wubi 的 `z` 用作反查拼音前缀，表中也有 `zz*` 符号编码）。
- Keyboard Inspector 里的 IME 显示只是调试用的一行文字；正式的 preedit / 候选窗口留到 M2。
- Unifont 缺少部分 CJK 扩展字（候选中显示为方框），见 plan.md §9.2。

## 下一步：M2 Notepad 基础功能

自研 textedit、文件读写、基本快捷键、Preedit 与候选窗口、输入法切换。
