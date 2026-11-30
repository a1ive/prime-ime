# PRIME — PRe-boot Input MEthod

面向 UEFI Preboot 环境的轻量、可移植、多语言输入法引擎（C 语言，完全离线）。同时可在 Windows / Linux 下通过 SDL3 运行和测试。

设计与路线图见 [plan.md](plan.md)，当前进度见 [progress.md](progress.md)。

## 当前状态

- M0（基础运行环境）：clang/lld UEFI 工具链、libc shim、UEFI 与 SDL3 平台层、自研 LVGL 键盘 indev、逻辑动作与 F 键映射、Unifont 加载器、Keyboard Inspector。
- M1（IME Core + 五笔）：双数组 Trie 词典格式、dictgen / dicttool、Engine / Context API（`include/prime_ime.h`）、Table Engine、五笔86、命令行测试 harness。
- M2（Notepad 基础功能）：自研编辑控件（gap buffer、撤销 / 重做、选择）、内嵌 preedit 与候选窗口、文件读写（UTF-8 / UTF-16，LF / CRLF）、快捷键、状态栏。
- M3（中文全拼）：音节 ID 词典（luna_pinyin 读音 + rime-essay 词频，OpenCC t2s 转为简体）、Phonetic Engine（音节图、Lattice、Viterbi、简拼、末音节补全、隔音符、纠错拼写）、整句与部分选择。
- M4（日文输入）：Mozc OSS 词典、罗马字转假名、整句假名汉字转换、文节候选与边界调整、F6–F10 字形转换。
- M5（EFI Protocol）：`EFI_PRIME_PROTOCOL`（`protocol/prime_protocol.h`）、驱动 PrimeDxe.efi（多个应用共享已加载的词典）、客户端（找到常驻驱动 → 从应用目录加载 PrimeDxe.efi → 进程内引擎，三种方式走同一套协议代码）；用户词典与学习（默认关闭，写临时文件再改名，由驱动节流保存）。
- M6（Markdown 预览）：MD4C 解析为文档树，用原生 LVGL 控件渲染（spangroup 段落、网格表格、代码块、列表、引用、提示块、脚注），Notepad 中 Ctrl+P 在原文与预览之间切换；Unifont 样式变通（标题放大、伪粗体、斜体用颜色）。
- M10 第一步（Windows 输入法）：`PrimeTsf.dll`，TSF 文本服务（Win32 + GDI，约 290 KB，不依赖 LVGL / SDL3），词典只读映射、多进程共享；简体、繁体、香港、日语四个 profile。
- M7（繁体中文、粤语与地区字形）：倉頡五代、速成、粵拼、注音（大千键盘），词典按需加载，预编辑按 `[preedit]` 显示字根或注音符号；FreeType 渲染 Noto Sans CJK Super OTC（按需读取文件、字形缓存），按输入法语言选择 SC / TC / HK / JP / KR 字形，Unifont 兜底缺字。

## 目录

```
include/          公共头文件（prime.h、IME API、词典格式、键事件 / 逻辑动作 / keymap / INI / UTF-8）
core/             IME Core（libprime.a）：Engine / Context、词典与双数组 Trie、候选、标点、keymap、INI、UTF-8
engines/table/    Table Engine（五笔、仓颉、速成等形码）
engines/phonetic/ Phonetic Engine（全拼，以后的注音、粤拼）
engines/japanese/ 日语罗马字组合、带词性连接代价的 Viterbi 解码和文节编辑
methods/          输入法配置（methods/<id>.ini），如 pinyin/pinyin.ini、wubi/wubi86.ini、cangjie/cangjie5.ini
libc/             UEFI 精简 libc shim（mem*/str*/qsort/strto*/snprintf/setjmp/malloc）
platform/         平台抽象：common（LVGL indev、日志、主循环）、uefi、sdl；win32（VK 翻译）、tsf（Windows 输入法 DLL）
widgets/font/     字体：Unifont 加载器（含伪粗体）及 unifont*.bin 格式；FreeType 字体（prime_ftfont）、
                  字体文件块缓存与 TTC 字面列表（prime_fontfile）、按 [font] 配置和地区组装字体（prime_fontset）
widgets/markdown/ Markdown：MD4C → 文档树（prime_md.c，不依赖 LVGL）→ LVGL 控件（prime_markdown.c）
widgets/textedit/ 编辑控件：gap buffer、文件编码转换、LVGL 绘制
widgets/ime/      IME 前端：preedit、候选窗口
protocol/         EFI_PRIME_PROTOCOL 定义（BSD-2-Clause）、协议实现（service）、PrimeDxe 驱动、应用侧客户端
apps/notepad/     Notepad
apps/keyinspect/  Keyboard Inspector
apps/primetest/   PrimeTest.efi：在固件中检查驱动、协议、卸载与学习
config/           lv_conf.h（只写覆盖项）
data/             prime.ini、layouts/*.ini
tools/fontgen/    Unifont .hex → unifont*.bin
tools/dictgen/    词典前端（Python）：上游词典 → 代价 → dicttool 输入
tools/dicttool/   词典构建器（C 主机工具）：双数组 Trie → *.dict
tools/qemu/       QEMU/OVMF 冒烟测试脚本
tests/            主机单元测试；tests/harness/ 按键序列 → 转换结果
cmake/            UEFI 工具链文件、LVGL 构建
```

构建用到的上游源码（LVGL、SDL、Mozc、OpenCC、Rime…）是 `deps/` 下的 git submodule；EDK2 头文件、Unifont 和只作参考的上游仓库放在 `ref/`。`ref/` 和 `qemu/`（QEMU、OVMF、ESP）不入库，布局见 plan.md §5.1、§5.4。

## 构建

需要：clang / lld-link / llvm-ar（LLVM ≥ 17）、CMake ≥ 3.21、Ninja、Python 3。Windows 上可直接使用 Visual Studio 自带的 LLVM、CMake 和 Ninja，`scripts/build.ps1` 会通过 vswhere 自动找到它们。

先获取上游源码：

```powershell
git submodule update --init          # deps/（Mozc 等仓库较大，submodule 默认浅克隆）
```

```powershell
scripts/fetch-deps.ps1               # ref/：EDK2 MdePkg/Include 和 Unifont 18.0.01（已有则跳过）
scripts/fetch-deps.ps1 -NotoCJK      # 另外下载 Noto Sans CJK 2.004 Super OTC（117 MB，可选）
```

没有 `ref/NotoSansCJK.ttc` 时只部署 Unifont，应用照常运行；也可以用 `-DPRIME_NOTO_CJK_FONT=<文件>` 指定字体位置。

然后构建：

```powershell
scripts/build.ps1 uefi-x64 -Deploy   # EFI 镜像 → build/uefi-x64/stage，并复制到 qemu/uefi/EFI/PRIME
```

```powershell
scripts/build.ps1 uefi-aa64          # AArch64
```

```powershell
scripts/build.ps1 sdl -Test          # 桌面 SDL3 版本 + 单元测试
```

```powershell
scripts/build.ps1 win-x64            # Windows 输入法 PrimeTsf.dll + 数据（Release，静态 CRT）
```

```powershell
scripts/build.ps1 win-x86            # 32 位程序用的 DLL（win-arm64 同理），只构建 DLL
```

UEFI 构建会用主机编译器（`PRIME_HOST_C_COMPILER`，默认 clang）单独构建 dicttool。词典的上游源码目录默认在 `deps/` 下：`rime-wubi`（`PRIME_RIME_WUBI_DIR`）、`rime-luna-pinyin`（`PRIME_RIME_LUNA_DIR`）、`rime-essay`（`PRIME_RIME_ESSAY_DIR`）、`OpenCC`（`PRIME_OPENCC_DIR`）。拼音词表可用 `-DPRIME_PINYIN_VOCABULARY=essay-simp` 改为 rime-essay-simp（不是 submodule，需自行克隆到 `ref/rime-essay-simp` 或用 `PRIME_RIME_ESSAY_SIMP_DIR` 指定，词典 11 MB，但停更于 2021 年，缺少新词，见 progress.md M3）。

工具已在 PATH 中时也可以直接使用 preset：`cmake --preset uefi-x64`、`cmake --build --preset uefi-x64`、`ctest --preset sdl`。

每个构建都会生成与 ESP 上 `EFI\PRIME\` 结构相同的 `build/<preset>/stage/`：

```
Notepad.efi           (SDL 版本为 notepad.exe)
KeyInspector.efi      (SDL 版本为 keyinspect.exe)
PrimeDxe.efi          (EFI_PRIME_PROTOCOL 驱动，仅 UEFI)
PrimeTest.efi         (固件内的协议检查，仅 UEFI)
prime.ini, notepad.ini
layouts/ansi.ini, jis109.ini
methods/pinyin.ini, wubi86.ini, japanese.ini, japanese-lite.ini,
        cangjie5.ini, quick5.ini, jyutping.ini, bopomofo.ini
dict/pinyin.dict      (rime-luna-pinyin + rime-essay，LGPL-3.0；OpenCC t2s，Apache-2.0)
dict/wubi86.dict      (rime-wubi，LGPL-3.0)
dict/cangjie5.dict, quick5.dict  (rime-cangjie、rime-quick + rime-essay 字频，LGPL-3.0)
dict/jyutping.dict    (rime-cantonese + essay-cantonese，ODbL-1.0，署名 CC-BY-4.0)
dict/bopomofo.dict    (rime-luna-pinyin + rime-essay，繁体，LGPL-3.0)
dict/japanese.dict, japanese-lite.dict  (Mozc OSS，含 IPAdic 和 Okinawa Dictionary 数据)
fonts/unifont.bin, unifont_jp.bin
fonts/NotoSansCJK.ttc (有 ref/NotoSansCJK.ttc 时；SIL OFL-1.1)
licenses/
```

## 运行

**QEMU**：`scripts/build.ps1 uefi-x64 -Deploy` 后运行 `qemu/run_qemu.bat`，在 UEFI Shell 中执行：

```
fs0:\EFI\PRIME\Notepad.efi notes.txt
fs0:\EFI\PRIME\KeyInspector.efi
```

文件路径相对 `EFI\PRIME\`，以 `\` 开头时从卷根开始。注意 `run_qemu.bat` 用 `snapshot=on` 挂载 ESP，保存的文件在 QEMU 退出后不会保留。

**PrimeDxe**：应用默认先找常驻的 PrimeDxe，没有就从自己的目录加载它（`prime.ini` `[ime] driver`），驱动随后常驻，之后启动的应用直接共用已加载的词典。也可以在 Shell 中预先加载，或用 `dh -p 06fd260f-8dd6-4c26-8849-d28b49b26668` 找到它的句柄后 `unload`（仍有应用打开的输入会话时拒绝卸载）：

```
fs0:\EFI\PRIME\> load PrimeDxe.efi
fs0:\EFI\PRIME\> PrimeTest.efi
```

Secure Boot 开启时未签名的 PrimeDxe.efi 无法加载，应用会自动改用进程内引擎。学习功能（`[ime] learning = true`）需要可写的 ESP，用户词典保存在 `EFI\PRIME\user\<id>.dict`。

**自动冒烟测试**（无界面运行，发送按键并截图到 `build/qemu-smoke/`）：

```powershell
python tools/qemu/qemu_smoke.py --arch x64 --steps "wait:25;key:f12;key:ctrl-k;type:hello;shot:inspector;key:ctrl-q;wait:3"
```

```powershell
python tools/qemu/qemu_smoke.py --arch x64 --set ime.learning=true --run "PrimeTest.efi learn" --steps "wait:40"
```

`--run` 可重复，依次写入 startup.nsh；`--set` 修改临时 ESP 中的 prime.ini。PrimeTest 的结果在 `build/qemu-smoke/out-<arch>/serial.log`。

**桌面**：`build/sdl/stage/notepad.exe [--size 1280x800] [--zoom 2] [FILE]`、`build/sdl/stage/keyinspect.exe`。桌面版不启用系统输入法（不调用 `SDL_StartTextInput`），PRIME 看到的是原始按键，与 UEFI 下一致。

**Windows 输入法**：构建 `win-x64`（和 `win-x86`、`win-arm64`）后运行：

```powershell
scripts/tsf.ps1 install
```

脚本把各 preset 的 stage 组装成安装包 `build/package/PRIME`（`scripts/tsf.ps1 package` 只组装），再运行其中的 `PrimeSetup.exe`（需要时请求管理员权限）。安装包可以复制到其他机器（Windows 7 及以上、WinPE），直接运行 `PrimeSetup.exe [install|uninstall] [目录]`，不需要 PowerShell；32 位 Windows 用 `x86\PrimeSetup.exe`。

文件安装到 `%ProgramFiles%\PRIME`，DLL 注册到中文（简体、繁体、香港）和日语。按 Win+Space 切换到「PRIME 输入法」；如果列表中没有，在 设置 › 时间和语言 › 语言和区域 › 语言选项 › 键盘 中添加。单击 Shift、`Ctrl+Space` 或半角/全角键开关输入法，`Ctrl+Shift+Space` 切换方法（也可右键单击任务栏上的输入法图标）。各 profile 的方法在 `prime.ini` 的 `[windows]` 段配置。重新安装时跳过没有变化的文件；运行中的程序正在使用的文件（已加载的 DLL、已映射的词典）改名为 `*.old`，重启时由 Windows 删除。之后启动的程序使用新文件，已在运行的程序继续使用旧文件。卸载：`scripts/tsf.ps1 uninstall`，或运行安装目录中的 `PrimeSetup.exe uninstall`。设置环境变量 `PRIME_TSF_LOG=<文件>` 后，加载词典等消息会写入该文件（否则只用 OutputDebugString 输出）。

**测试 harness**（不需要图形界面，`ctest --preset sdl` 会运行 `tests/harness/*.txt` 中的用例）：

```powershell
build/sdl/prime_harness.exe --data build/sdl/stage --method wubi86 "wqvb{Space}" "khlg,"
```

```powershell
build/sdl/prime_harness.exe --data build/sdl/stage --method pinyin "woshizhongguoren" "zgrmjfj{Space}"
```

每个按键打印逻辑动作、处理结果、preedit 和当前候选页。用例格式见 `tests/harness/harness.c`。`tests/harness/pinyin_eval.txt` 是拼音整句准确率评测集（不在 ctest 中，结果是得分而不是通过 / 失败）。

**词典工具**：`build/sdl/tools/dicttool/dicttool.exe info|lookup|predict|bench build/sdl/stage/dict/wubi86.dict ...`（拼音词典的键写成空格分隔的音节：`lookup pinyin.dict "zhong guo"`）（`bench` 测量查找和前缀遍历速度，SDL 预设是 Debug 构建，测性能时请用 Release 构建的 dicttool）。

日语构建读取 `deps/mozc`，也可用 `PRIME_MOZC_DIR` 指定源码目录。默认加载完整词表。需要较小词典时，将 `prime.ini` 的 `[ime] methods` 中的 `japanese` 换成 `japanese-lite`。Mozc 和词典数据的许可证随部署目录分发。

在主机运行 `cmake --build --preset sdl --target japanese_eval` 可重做 §4.2 的 308 条评测。每条输入的首选文本、读音区间和断言结果，以及量化和裁剪引起的差异，写入 `build/sdl/dictgen/mozc/evaluation/`。

## Notepad

纯文本编辑器，带 Markdown 预览，用于集成测试 IME。F1 显示全部快捷键。

| 按键 | 功能 |
|---|---|
| Ctrl+N / O / S，Ctrl+Shift+S | 新建、打开、保存、另存为 |
| Ctrl+Z / Y，Ctrl+X / C / V，Ctrl+A | 撤销、重做、剪切、复制、粘贴、全选 |
| Ctrl+F 或 F2，F3 / Shift+F3 | 查找，下一个 / 上一个 |
| Ctrl+G | 跳到行 |
| Ctrl+P | Markdown 预览（只读；方向键、PageUp / PageDown、Space、Home / End 滚动，Esc 或 Ctrl+P 返回原文） |
| F12 / F11 | IME 开关 / 下一个输入法（全拼 → 五笔86 → 日语 → 倉頡 → 速成 → 粵拼 → 注音） |
| F4 / F5 | Keyboard Inspector 行 / 字形地区（自动 → SC → TC → HK → JP → KR → Unifont） |
| Ctrl+Q | 退出（有未保存修改时先确认） |

编码（UTF-8、UTF-8 BOM、UTF-16LE/BE）和换行符（LF / CRLF）在打开时识别，保存时保持不变。

预览支持 CommonMark 与 GitHub 扩展（表格、删除线、任务列表、自动链接、`> [!NOTE]` 提示块、脚注）。图片只显示替代文字，HTML 按原文显示，不支持 LaTeX 和语法高亮。进入预览时滚动到光标所在的块。`tests/markdown/sample.md` 是各种元素的示例：

```powershell
python tools/qemu/qemu_smoke.py --copy tests/markdown/sample.md --app "Notepad.efi sample.md" --steps "wait:25;key:ctrl-p;wait:3;shot:preview;key:ctrl-q;wait:3"
```

全拼输入：字母组成拼音，preedit 按最优切分显示音节（`wo shi zhong guo ren`），第一个候选是整句，其后是从当前位置开始的词（长的在前）。

| 按键 | 功能 |
|---|---|
| Space / 1–9 | 选择高亮 / 编号候选；只覆盖部分拼音时转换这一部分，继续转换其余部分 |
| ' | 音节分隔（`xi'an` → 西安） |
| Backspace | 删除最后一个字母；没有剩余字母时撤销上一次选择 |
| Enter / Esc | 按原样提交拼音 / 取消 |
| - = 或 PageUp / PageDown，↑ ↓ ← → | 翻页，移动高亮 |
| 标点、其他字符 | 先提交（高亮候选 + 其余部分的整句），再输入该字符 |

简拼（`zg` → 中国，声母或 zh / ch / sh）、末音节补全（`zhongg` → 中国）和纠错拼写（`lue` / `nue`、`jv`、`guen`）自动生效；若整个输入能用完整拼写切分，则不再考虑简拼（与 Rime 相同）。

日语输入时，输入 `nihongo` 会显示「にほんご」，按 Space 转为「日本語」，Enter 提交整句。转换中用 ← / → 移动文节，Space 或 ↑ / ↓ 更换候选，数字键选择当前页的候选。Shift+← / Shift+→ 缩短或伸长当前文节，固件也可用 Ctrl+K / Ctrl+L。F6、F7、F8 分别转平假名、全角片假名和半角片假名，F9 / F10 使用该文节对应的原始输入生成全角 / 半角英数。Esc 从转换退回假名，再按一次清空输入。

倉頡、速成的预编辑显示字根（`hqi` → 竹手戈 → 我），候选按 rime-essay 字频排序，补全候选附带其余编码的字根。倉頡与 Rime 默认的「常用」字集相同，隐藏 CJK 扩展 A–J 及兼容汉字（`[table] extended_charset = true` 可显示），速成保留增补字。粵拼不输入声调（`ngohaihoenggongjan` → 我係香港人），简拼的多字母声母为 ng / gw / kw。

注音使用大千键盘，预编辑显示注音符号。组字时 `1 2 5 8 9 0 , . / ; -` 输入注音，`6 3 4 7` 是二至四声和轻声，音节后的 Space 是一声；声调用于切分音节，不参与筛选（词典无声调）。声调之后再按 Space 转换，Shift+1…9 选择当前页的候选，PageUp / PageDown 翻页，Enter 提交显示的注音符号。标点在 Shift 键上（`<` → ，、`>` → 。）。

`prime.ini` 列出的输入法在启动时只读取第一个的词典，其余在首次切换到时读取（Notepad 日志记录 `ime: method <id> ready in N ms`）。

## Keyboard Inspector

显示固件（或 SDL）上报的原始按键数据、PRIME 规范化后的键事件，以及 keymap 映射出的逻辑动作，用于排查固件键盘兼容性（plan.md §7.1）。

| 按键 | 功能 |
|---|---|
| F12 | IME 开关 |
| F11 | 下一个输入法（`prime.ini` 的 `[ime] methods`） |
| F2 | 字形地区（自动 → SC → TC → HK → JP → KR → Unifont） |
| Ctrl+Q | 退出 |

按键先交给 IME（`prime_context_t`），未被消费的按键再交给底部的文本框；上屏文字插入文本框，下面一行显示 preedit 和当前候选页（正式的候选窗口在 M2 的 Notepad 中实现）。

## 许可证

代码主体采用 [MPL-2.0](LICENSES/MPL-2.0.txt)；静态库的公开 API 头文件（`include/`）和 EFI Protocol 定义（M5 的 `protocol/prime_protocol.h`）采用 [BSD-2-Clause](LICENSES/BSD-2-Clause.txt)，以便任何许可证的代码（固件、GRUB、闭源应用）调用。划分见 [LICENSE](LICENSE)，每个文件以 SPDX 标识声明。词典、码表、字体等数据作为独立文件分发，各自保留上游许可证；`unifont*.bin` 和 `NotoSansCJK.ttc`（原样分发）以 SIL OFL-1.1 分发；`wubi86.dict` 由 rime-wubi 编译、`pinyin.dict` 由 rime-luna-pinyin 与 rime-essay 编译（经 OpenCC t2s 转换，Apache-2.0），按 LGPL-3.0 分发，对应源码为 `tools/dictgen`、`tools/dicttool` 及词典 INFO 段记录的上游版本（`dicttool info`）。许可证随部署目录 `licenses/` 提供。

Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved. PRIME 的 UEFI 与桌面应用静态链接 FreeType，按 FreeType License（FTL）使用，见 `licenses/FreeType-FTL.txt`。
