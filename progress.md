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
- ~~尚无 LICENSE 文件~~ 已于 2026-11-29 确定：主体 MPL-2.0，公开 API 头文件（`include/`）与 EFI Protocol 定义 BSD-2-Clause；见 `LICENSE`、`LICENSES/`。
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

## M2：Notepad 基础功能 — 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| 自研 textedit | `widgets/textedit/prime_textbuf.c`：gap buffer、增量维护的行索引、撤销 / 重做（连续输入、Backspace、Delete 合并为一步，记录修改状态）、按码点和单词移动、查找；不依赖 LVGL，主机上单元测试。`prime_textedit.c`：基于普通 `lv_obj` 的 DRAW_MAIN 绘制，只画可见行，Tab 对齐，行号栏，选区，光标闪烁，鼠标点击 / 拖动选择，单行模式（对话框） |
| Preedit 与候选窗口 | Preedit 插在光标处绘制，文节下划线，焦点文节加底色；`widgets/ime/prime_ime_ui.c` 把 IME 接到 textedit：上屏、preedit、浮动候选窗（编号、剩余编码提示、高亮、页码，放不下时显示在上方），点击编辑区前先提交组字 |
| 文件读写 | 平台层新增 `prime_platform_write_file()`（UEFI：原地写入后用 SetInfo 截断，不先删除文件）；`prime_textcodec.c`：UTF-8 / UTF-8 BOM / UTF-16LE / UTF-16BE，LF / CRLF，保存时保持原格式 |
| 基本快捷键 | 新建 / 打开 / 保存 / 另存为 / 退出（有未保存修改时确认）、撤销 / 重做、剪切 / 复制 / 粘贴、全选、查找（F2 / Ctrl+F，F3 / Shift+F3）、跳到行（Ctrl+G）、Shift+方向键选择、Ctrl+方向键按词移动、自动缩进、F1 帮助 |
| 输入法切换 | F12 开关、F11 切换（keymap），状态栏显示当前方法、指示符和开关键 |
| 状态栏 | 行列号、编码与换行符、提示信息、IME 状态；标题栏显示文件名和修改标记；F4 显示 Keyboard Inspector 行（plan.md §8.1） |
| 命令行参数 | 平台层新增 `prime_platform_arg*()`：UEFI 从 LoadOptions 解析（跳过映像名），SDL 取位置参数；`Notepad.efi notes.txt` |

### 验证

- 主机单元测试新增 gap buffer（4000 次随机插入 / 删除与模型比对，每步校验行索引，然后全部撤销、全部重做）、撤销合并与修改状态、单词移动、查找、编码往返（含代理对、孤立代理、奇数长度）。
- UEFI x64 / AArch64 构建无警告。QEMU（`qemu_smoke.py --app "Notepad.efi notes.txt"`）实测：
  - 输入、回车自动缩进、五笔组字（preedit 下划线、候选窗位置、翻页）、标点、保存、新建、在打开对话框中输入路径重新打开（内容与字节数一致）、Shift+← 选择、F4 Keyboard Inspector、F1 帮助、Ctrl+Q 退出。
  - 2.2 MB、136925 行的文件：解码和建立行索引 54 ms，PageDown、Ctrl+End、Ctrl+G 跳到第 50000 行响应正常。
- SDL 桌面版能启动并打开同一文件（没有自动按键注入，桌面上只做了启动检查）。

### 与 plan.md 的差异 / 实现决定

- 键盘输入不走 LVGL 的 `LV_EVENT_KEY`（LV_KEY 不带修饰键，无法区分 Shift+←）：Notepad 的 indev hook 依次交给 IME、快捷键、当前 textedit（`prime_textedit_handle_key()`），LVGL 只处理指针。
- textedit 用普通 `lv_obj` 加事件回调实现，没有定义 LVGL 类（v10 的类结构在私有头文件中）。
- 不自动换行，长行横向滚动。查找只对 ASCII 字母忽略大小写。剪贴板只在程序内部，不接系统剪贴板。
- 文件路径相对 `EFI\PRIME\`，以 `\` 开头时从卷根开始；SDL 版相对可执行文件目录。还没有文件浏览器，路径要手动输入。
- 新增 `notepad.ini`（`[editor] tab_width`、`line_numbers`）；状态栏提示一直保留到下一次按键。
- LVGL v10 的 `lv_display_get_*_resolution(NULL)` 返回 0，不会回退到默认显示器（候选窗口曾因此被固定在左上角），改用 `lv_layer_top()` 的尺寸。

### 未完成 / 已知限制

- 固件不置位 `EFI_SHIFT_STATE_VALID` 时无法用 Shift+方向键选择（Ctrl+Shift+S 同理），只能用鼠标；OVMF 无此问题。
- 没有鼠标滚轮和滚动条。光标按码点移动，组合字符序列中间也会停下。
- 撤销历史不设上限。
- `qemu/run_qemu.bat` 用 `snapshot=on` 挂载 ESP，保存的文件在 QEMU 退出后丢失（plan.md §5.4）；`qemu_smoke.py` 用可写的临时 ESP。
- 文节调整的显示已实现，但五笔只有一个文节，要到 M4（日语）才能实际验证。

## M3：中文全拼 — 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| 引入 rime-essay | `tools/dictgen/dictgen.py rime-pinyin`：luna_pinyin 提供单字读音和多音字词组读音，essay 提供词表和词频；没有读音的词按 librime `EntryCollector` / `ScriptEncoder` 的规则自动编码（低于该字总权重 5% 的读音不用，每词最多 32 种组合，每种组合取整词权重）；百分比权重乘以 essay 词频 |
| OpenCC 简体转换 | 编码在繁体上完成，之后用 OpenCC t2s（兼容汉字规范化 + TSPhrases / TSCharacters 最大正向匹配）转换，合并后相同的词条权重相加（乾 / 幹 → 干 gan）。单字有多个目标字时按读音选择：取第一个有同样读音（优先有权重的读音）的目标，例如 乾 qian 保持 乾、乾 gan → 干，徵 zhi 保持 徵，於 wu 保持 於，祇 zhi → 只 |
| 音节 ID Trie | 词典格式 v3：新增 `PRIME_DICT_KIND_PHONETIC` 和 SYLL 段（音节表，每行一个音节及其纠错拼写，按拼写升序，所以同一前缀的音节标签连续）。dicttool `-k phonetic` 把 "zhong guo" 形式的键转换为音节符号 U+E000 + i；`#~ alias<TAB>syllable` 行声明纠错拼写。运行时校验 SYLL（行数等于字母表大小、升序、字符集、长度）。Trie 新增按标签步进和子节点迭代器（沿 LINK 链） |
| Phonetic Engine | `engines/phonetic/phonetic.c`：音节图（每个位置的完整拼写、纠错拼写、简拼、末音节补全，表示为标签区间）→ 沿音节图和 Trie 同时遍历得到 Lattice（每对位置保留最优词）→ Viterbi 求整句 → 候选（整句，然后是从当前位置开始的词，按覆盖长度降序、代价升序，去重）。代价为 500 × −ln p 加拼写惩罚（简拼 1151 = ln 10，补全 1498 = ln 20，与 Rime 相同；纠错 500）。无法解释的字母以原字母通过（代价 12000） |
| 音节切分与剪枝 | 移植 Rime syllabifier 的剪枝：路径的类型取其中最差的拼写类型（完整 < 补全 < 简拼），比到达输入末尾的最优路径更差的拼写以及到不了末尾的边都去掉。所以 `nihao` 不会出现 你好啊（ni + h(ao) + a），`ni` 不会补全成 年，而 `zhon` 仍补全为 中、`zg` 仍按简拼转换 |
| 简拼 | 首字母及 zh / ch / sh（`abbreviation_initials`）：`zg` → 这个 / 中国，`bjdx` → 北京大学，`zgrmjfj` → 中国人民解放军；混合输入 `shurfa` → 输入法 |
| 智能 ABC 级别转换 | 整句候选、部分选择（选中的词转为汉字，其余拼音继续转换，全部转换完后一次上屏）、Backspace 先删字母再撤销选择、Enter 提交原始拼音、标点先提交（高亮候选 + 其余部分的整句）、`'` 隔音符 |
| 输入法 | `methods/pinyin/pinyin.ini`（全拼，`[phonetic]` 选项见引擎文件头）；`prime.ini` 默认 `methods = pinyin, wubi86` |

### rime-essay 与 rime-essay-simp 的取舍

两者都是 LGPL-3.0，都没有读音，都需要 luna_pinyin（繁体）提供读音，所以无论选哪个都要用 OpenCC 转换读音表。对比：

| | rime-essay + OpenCC t2s | rime-essay-simp |
|---|---|---|
| 维护 | 活跃（本次使用 2026-11-12 的 d95eeae） | 2021-03 之后未更新 |
| 词条 | 44 万（编码后 49.3 万条） | 24 万（编码后 33.0 万条） |
| pinyin.dict | 19.0 MB | 11.4 MB |
| 整句评测（`tests/harness/pinyin_eval.txt`，98 句日常 / 新闻 / 技术 / 办公 / 多音字） | 97 / 98 | 96 / 98 |
| 新词（新冠、元宇宙、内卷、抖音、微信、区块链、云计算、网红、点赞、吐槽、颜值、碳中和、美团、知乎…） | 有 | 都没有 |

整句准确率相近，但 essay-simp 缺少近年的常用词，且已停止维护；essay 的修正（如 2026 年移植的 OpenCC 修复）会持续流入。转换带来的问题（简繁一对多）由按读音转换和权重合并处理。这也是 Rime 自己的做法（luna_pinyin_simp 用 essay + t2s），并且 M7 的繁体方案可以直接复用同一份数据。

因此默认使用 **rime-essay + OpenCC t2s**；`-DPRIME_PINYIN_VOCABULARY=essay-simp` 可改用 essay-simp（dictgen `--vocabulary-simplified`：先把 luna_pinyin 转为简体，再用简体词表编码），用于需要更小词典的场合。

### 验证

- 主机单元测试 42933 项全部通过。新增：拼音词典构建（音节表、纠错拼写、标签顺序、子节点迭代器、构建器错误）、SYLL 损坏检测（不升序、非法字符、行数不符、缺少换行、缺少 SYLL 段）、1500 轮随机位翻转后加载词典并输入（不得越界或死循环）、引擎行为（整句、部分选择、Backspace 撤销、简拼、补全、纠错、隔音符、翻页、标点、Enter / Esc、64 字母上限、切换输入法时释放工作内存、内存泄漏计数）。
- harness：`tests/harness/pinyin.txt` 48 条回归用例（ctest `harness_pinyin`），五笔86 用例不变。
- 词典：332804 个键、493221 条、424 个音节 + 55 个纠错拼写、最长 19 个音节，19.0 MB；dictgen 4.5 s，dicttool 1.4 s。`dicttool bench`（Debug）：全树遍历 7.4 ms（22.2 ns/键）。
- 转换速度（桌面 Debug 构建，每次按键重建整个 Lattice）：63 个字母的整句平均每键 0.8 ms；63 个字母全为简拼（`zgrmjfj…`）约 2 ms；最坏情况 64 个 `sh` 交替约 5 ms。每个起点的 Trie 步数上限 40000。
- UEFI x64 / AArch64 构建无警告。QEMU 中 Notepad 实测：`woshizhongguoren` → 我是中国人、部分选择（中国ren → 人）、`zg`、`jintiantianqibucuo` + `，`、`shurfa` → 输入法、`。`、F11 切到五笔后 `wqvb` → 你好；AArch64 上 `zhonghuarenmingongheguo`、`zgrmjfj` → 中国人民解放军、`xi'an` → 西安。
- 加载时间（Keyboard Inspector，两个输入法，含 CRC 校验，vvfat）：x64 402 ms，AArch64 329 ms（M1 只有五笔时分别为 76 ms、105 ms）。

### 与 plan.md 的差异 / 实现决定

- 音节表存在词典里（SYLL 段），不写死在 C 代码中：音节标签与拼写一起由词典决定，M7 的注音、粤拼可以直接复用引擎。
- 纠错拼写（lue / nue → lve / nve、jv → ju、guen → gun、guei → gui、jiou → jiu）由 dictgen 按 Rime pinyin.yaml 的 spelling_correction 生成。lue / nue 是常见的键盘拼法，所以纠错惩罚取 500 而不是 Rime 的 ln 100。
- 末音节的前缀视为补全（类型介于完整拼写和简拼之间）；单独的首字母既是简拼也是补全。
- 模糊音（P2）和 Rime 的 key_correction（`zhonguo`、`tain` 等键位纠错）没有实现。
- preedit 显示最优路径的音节边界（自动边界用空格，用户输入的 `'` 原样显示）；已转换部分是 CONVERTED 文节，其余是 INPUT 文节。Context 的文节数组扩大到 16 个。
- 引擎类新增 `context_fini`：Phonetic Engine 的工作内存（约 300 KB：65 × 65 的 Lattice 最优边矩阵 100 KB、候选池 128 KB、去重表 64 KB）在第一次输入时分配，切换输入法或销毁 Context 时释放。
- 输入上限 64 个字节（音节边界用 uint64 位图）；超出的字母被忽略。
- **构建系统修复**：UEFI 构建（CMake Generic 平台 + Windows 上的 clang）没有生成依赖文件（`CMAKE_DEPFILE_FLAGS_C` 为空，而 Ninja 规则要求 GCC 风格的 depfile），头文件修改后依赖它的目标文件不会重新编译。本次修改 `prime_dict_t` / `prime_method_t` 后，旧的 `punct.c.obj` / `candidate.c.obj` 与新结构不一致，QEMU 中标点和五笔失效。现在在 CMakeLists.txt 中为 UEFI 构建设置 `-MD -MT <DEP_TARGET> -MF <DEP_FILE>`。M0–M2 期间若改过头文件，旧的 UEFI 构建目录可能有同样问题，重新配置后会全部重建。

### 未完成 / 已知限制

- 只有词频（unigram），没有词间连接概率：`woxiangheyibeikafei` 得到"我想和一杯咖啡"（和比喝常见），是评测集中唯一的错误。
- 用户词典、词频学习、造词未实现（plan.md §6，M5 统一处理）。
- 每次按键重建整个 Lattice，没有增量更新；在慢速固件上长串简拼可能有可感知的延迟，需要在实机上测量（M8）。
- 部分罕用字和扩展区汉字（Unifont 未覆盖的）在候选中显示为方框（plan.md §9.2）。

## M1–M3 审查修复

- 词典加载器用 64 位算术校验 TRIE、LINK 和 KIDX 的计数与段长度。边界测试覆盖两种 LINK 宽度、计数乘法和键数加一。
- Notepad 在打开或另存前检查 255 字节的 UTF-8 路径上限。另存写入成功才更新当前路径。载入文档时先分配新文本和行索引，失败会保留旧文本、撤销历史和修改状态。
- SDL 窗口关闭请求会等待此前的按键处理完毕。文档有修改或仍在预编辑时，Notepad 提供放弃和取消两项操作。拼音和五笔预编辑期间按 Ctrl+S 会按 Enter 的语义提交再保存，编辑器内存不足时可重试。
- 拼音部分选词、整句提交和带标点提交在改变输入进度前预留缓冲区。分配失败的回归用例检查候选、预编辑和重试结果。
- OpenCC 兼容字表已加入拼音数据构建依赖。在独立构建目录中分别新增、修改和移除该表，三次均触发 TSV 重建；移除后 SHA-256 恢复到初始值。
- SDL 的 5 组 CTest 全部通过，包括 42989 项主机检查、35 项 Notepad 检查、39 条五笔和 49 条拼音 harness 用例。拼音整句评测仍为 97/98，唯一差异为“和 / 喝”。
- UEFI x64 和 AArch64 构建均无警告，x64 已部署。两种架构在 QEMU 内分别用拼音和五笔预编辑保存同一个文件，随后新建空文档并重新打开原文件，正文均为 7 字节的 `nihaowq`。默认 vvfat 的主机目录未完整回写。在两个架构各自的独立 FAT 镜像上重复保存，QEMU 退出后用 mtools 读取文件，7 个字节均一致。

## M4 日文输入法

日语已接入 Notepad、Keyboard Inspector 和主机 harness。默认方法为 `japanese`，裁剪版为 `japanese-lite`。两者共用 `engines/japanese/` 的解码器。

- 词典 v4 为日语词条保存左右词性 ID。读取器仍接受 v3 的形码和拼音词典。构建使用 Mozc `add20269d1d3` 的预展开词形和罗马字规则，并随词典部署 Mozc、IPAdic 和 Okinawa Dictionary 许可文本。
- 整句 Viterbi 计入词条代价、左词 `rid` 到右词 `lid` 的连接代价、句首前缀及句末后缀代价，再沿最优路径切分文节。每个读音位置都能回退到输入假名。每次最多组合 128 个读音码点，焦点文节按两侧词性计算最多 32 条局部路径，候选按显示文本去重。
- 与 Mozc 的 `ONLY_MID` 模式相同，文节候选和调整后的文节内部不得出现语法上的文节边界（如「日本後」「日本5」不再作为「にほんご」的候选），找不到这样的路径时回退到整段假名。
- 调整边界时，在受影响区间内按指定断点重新解码，断点之后的区间像整句一样可再切分为多个文节，并保留区间外其他文节的选择。组字和转换中，输入法未处理的按键不再交给编辑器。主机回归分别检查预编辑文本、以读音码点计的文节区间、焦点和最终上屏文本。x64 和 AArch64 的 QEMU Notepad 中已检查初次转换、选中「教は」后调整第二文节，以及 Enter 提交后的正文。

### 词典大小与整句评测

full 将连接代价舍入到最接近的 128 倍数，用 1 字节保存，特殊连接代价 30000 单独编码。lite 使用相同矩阵，保留代价不超过 8500 的普通词条和不超过 5500 的专有名词词条。参考版本保留原始 16 位矩阵。

| 版本 | 词条 | 大小（MiB） | 首选等于目标（233） | 正则匹配（40） | 排除匹配（35） |
|---|---:|---:|---:|---:|---:|
| 主机参考 | 1,217,443 | 73.5 | 210 | 36 | 35 |
| full | 1,217,443 | 66.7 | 209 | 36 | 35 |
| lite | 659,820 | 38.3 | 193 | 35 | 35 |

量化后，4 条首选文本变化，1 条文节边界变化，2 条断言由通过变为失败。进一步裁剪后分别为 23、19、20 条。复测命令为 `cmake --build --preset sdl --target japanese_eval`。该目标先将运行时的 7,155,625 个边界判断与 Mozc 生成的判断函数逐对比较，再核对全部 5,350 个前后缀代价。逐条结果和排除原因见构建目录中的 `dictgen/mozc/evaluation/`。

SDL 的 7 组 CTest 全部通过，其中日语 harness 包含 33 条按键回归。UEFI x64 和 AArch64 构建均无警告。拼音整句评测仍为 97/98。

日语质量评测覆盖整句首选。预测、建议、跨文节候选排名和用户词典留待后续阶段。实体固件从 ESP 加载词典的耗时仍待测量。

## M7（先行）：繁体中文与粤语输入法

M7 的输入法部分先于 M5、M6 完成，地区字形（FreeType + Noto Sans CJK）见本文末尾的 M7 一节。新增 4 个输入法，引擎只加了通用能力，每个方案的差别都写在 `methods/<id>.ini` 和 dictgen 参数里。

| 方案 | 引擎 | 数据 | 词条 | 大小（MiB） |
|---|---|---|---:|---:|
| 倉頡五代 `cangjie5` | Table | rime-cangjie（base / stem / extended）+ rime-essay 字频 | 79,261 | 2.6 |
| 速成 `quick5` | Table | rime-cangjie 的首尾码 + rime-quick 增补字 | 30,163 | 0.3 |
| 粵拼 `jyutping` | Phonetic | rime-cantonese jyut6ping3 + essay-cantonese，去声调 | 697,379 | 33.7 |
| 注音 `bopomofo` | Phonetic | luna_pinyin + rime-essay（繁体），音节改写为大千键位 | 498,495 | 18.2 |

- 词典按需加载：`prime.ini` 列出的输入法启动时只解析 `[method]`，词典和引擎选项在首次被选中时读取（`prime_engine_open_method`）。打不开的输入法留在列表中，但不能选中，F11 会跳过。Notepad 的 SDL 测试由 0.65 s 降到 0.30 s。
- `[preedit]` 段把按键映射为显示文本，Table 与 Phonetic 共用。倉頡、速成显示字根，补全提示也显示字根；注音显示注音符号和声调，Enter 提交显示的注音。
- Table 引擎新增 `extended_charset`，与 librime 的 charset_filter 相同，隐藏 CJK 扩展 A–J 和兼容汉字。倉頡关闭它（Rime 默认「常用」），速成、五笔保持原样。
- Phonetic 引擎：输入字母表中的字符在组字时优先输入，即使该键绑定了选字（注音的 1 2 5 8 9 0）；Shift+数字仍然选字。`delimiters` 增加分隔键（注音声调 6 3 4 7，原样显示，按 `'` 切分），`space_delimiter` 让音节后的 Space 作为一声。无法解释的按键按显示文本回退。
- dictgen：rime-table 支持 `import_tables`、`--vocabulary`（use_preset_vocabulary 的字频）和 `--xform`；rime-pinyin 支持 `import_tables`、`--strip-tones`、`--corrections none` 和 `--spelling zhuyin-dachen`（按 rime-bopomofo zhuyin.yaml 的规则把拼音改写为大千键位，wong / weng 合并为 ㄨㄥ）。
- 粵拼不输入声调：数字键用于选字，与 Rime 默认拼写一致，声调可选。注音词典同样无声调，声调只用于切分音节，不参与筛选。
- harness 的 Shift+数字 / 符号改为美式键盘的实际字符（`{Shift+2}` → `@`），与 SDL 和固件一致。

SDL 的 11 组 CTest 全部通过：44313 项主机检查，倉頡 13、速成 9、粵拼 13、注音 18 条 harness 用例。拼音整句评测仍为 97/98。UEFI x64 和 AArch64 构建均无警告。QEMU x64 中，Keyboard Inspector 和 Notepad 依次用倉頡、速成、粵拼、注音输入「我的你好你好」，预编辑的字根和注音符号显示正常。ESP 上的数据合计 193 MB。

留待后续：倉頡词组（rime-cangjie 的 encoder 规则）、注音的台湾词汇（McBopomofo）与声调筛选、粵拼声调输入、CJK 扩展 B 的显示（Unifont Plane 2 只有 6586 个字形；Noto Sans CJK 也只含各地区标准用到的扩展 B 字）。地区字形选择已在 M7 完成。

## M5 准备：接口约定

plan.md §6 新增三条接口约定，静态库 `include/prime_ime.h` 已按约定修改，Protocol 将沿用同样的语义。

- **按键是否被消费**：修改状态的调用（`process_key`、`select_candidate`、`highlight_candidate`、`resize_segment`、`commit`、`reset`、`set_enabled`）返回 `prime_status_t`，成功时通过 `uint32_t *result` 写回结果标志。`PRIME_RESULT_NOMEM` 不再是公开标志，改为 `PRIME_E_NOMEM`；越界的候选序号返回 `PRIME_E_NOT_FOUND`。出错时 Context 不变，按键不得转给应用：IME 控件和 Keyboard Inspector 会丢弃该键。
- **提交文本恰好取走一次**：提交文本在 Context 中累积，不再在下一次调用开头清空（此前一次修饰键就会清掉上一个键提交的文本）。新增 `prime_context_peek_commit` / `consume_commit` / `take_commit`，`prime_state_t.commit_pending` 报告待取字节数。IME 控件改为插入成功后才移除文本，Keyboard Inspector 不再把超过 255 字节的提交截断。
- **缓冲区不足时重试**：`get_segments`、`get_reading_ranges` 改为全有或全无，容量不足时返回 `PRIME_E_BUFFER_TOO_SMALL` 并写回所需条数；getter 均无副作用。

为验证"出错时 Context 不变"，新增故障注入测试 `check_atomic`：对 Table、Phonetic、日语引擎的 15 组按键序列，在每个按键的每一次分配处依次注入失败。返回 NOMEM 时，状态、预编辑、文节、全部候选与提示、待取提交文本都必须与调用前一致，不带故障重试后的结果必须与正常调用相同；未报告 NOMEM 时，结果也必须与正常调用相同。首次运行发现：

- Phonetic 引擎首个按键分配状态失败时返回"未消费"，应用会收到原始字母；
- Table、Phonetic 忽略预编辑、候选和提示的分配失败，调用报告成功，但候选不全或为空；
- Table 输入成对引号时提交文本追加失败，引号丢失。

修复方式：上下文辅助函数在分配失败时记录 `c->oom`；Table 与 Phonetic 在入口保存输入状态，失败时恢复并重新计算预编辑和候选。缓冲区只增不减，重新计算之前的状态一定放得下。Phonetic 预留提交缓冲区时计入已累积的文本，日语引擎回滚时只截掉本次调用新增的提交文本。临时关闭 Table 的回滚后，该测试报告 20 处失败。

SDL 的 11 组 CTest 全部通过，共 46695 项主机检查；拼音整句评测仍为 97/98。UEFI x64 和 AArch64 构建均无警告。QEMU x64 的 Notepad 中依次用拼音和日语输入「我是中国人日本語」，提交文本只插入一次。

## M5：EFI Protocol — 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| Protocol 定义 | `protocol/prime_protocol.h`（BSD-2-Clause）：`EFI_PRIME_PROTOCOL`（GUID `06fd260f-8dd6-4c26-8849-d28b49b26668`，Revision 1.0），覆盖 §6 的全部操作，另有 SetEnabled、HighlightCandidate、TakeCommit。只依赖 EFI 基本类型；键码、动作、修饰键、结果标志等写成显式数值 |
| 协议实现 | `protocol/service.c`：把 Engine / Context API 包装成协议。列表输出为"列表头 + 条目 + 字符串池"，先计算大小再全部写入；Context 句柄只与登记的列表比较；静态断言保证协议数值和 1.0 结构体大小与 Core 一致 |
| PrimeDxe.efi | `protocol/driver.c`（子系统 boot service driver，约 115 KB）：从自身目录读取 prime.ini，Engine 与已加载词典由所有应用共享；协议装在 Image Handle 上；有 Context 时拒绝卸载；ExitBootServices 后所有调用返回 `EFI_UNSUPPORTED`；已安装时再次加载返回 `EFI_ALREADY_STARTED` |
| Protocol Client | `protocol/client.c`、`prime_client.h`：LocateProtocol → 从应用目录 LoadImage + StartImage PrimeDxe.efi → 进程内引擎。`[ime] driver = auto / resident / off`。三种方式走同一套协议代码，SDL 版也一样。Notepad（`widgets/ime`）和 Keyboard Inspector 改用客户端 |
| 用户词典 | `core/userdict.c`：每个方法一个，所有 Context 共享；记录用户选的非首选候选（形码：编码 → 候选；音码：输入 → 词，多次选择组成的整句另记为词组；日语：文节读音 → 文节文本），下次排在前面，最近使用的优先。每个方法最多 4096 条，满了淘汰最久未用的 |
| 写入策略 | `user/<id>.dict`：先写 `.tmp`，删除旧文件，再改名。主文件缺失或损坏时读 `.tmp`；读出 I/O 错误时不学习也不覆盖。保存节流（`save_interval`，默认 30 s）在协议调用内进行，最后一个 Context 销毁和驱动卸载时强制保存。只读介质上保存失败，修改留在内存，过一个间隔再试 |

### 验证

- 主机单元测试 51358 项全部通过。新增：
  - 用户词典格式：往返、逐字节截断和翻转全部拒绝、校验和正确但内容不一致（tick 超过时钟、使用次数为 0、越界、非法 UTF-8、控制字符、重复条目）、LRU 淘汰、时钟溢出前重新编号。
  - 学习：三种引擎的排序和读取，多个 Context 共享，关闭学习后既不使用也不记录，失败的调用不学习、重试只学一次，节流与强制保存，只读介质重试，`.tmp` 回退，读取 I/O 错误时阻止覆盖，清除。
  - 协议：大小查询与全有或全无、对齐、结构体 Size 扩展、非法按键、失效与伪造句柄、有 Context 时拒绝卸载、内存不足时 Context 不变、节流保存、ExitBootServices。
  - 客户端与直接调用 Context 对比：4000 个随机按键（两个方法、F11 / F12、选字、翻页、标点），每键比较状态、预编辑、文节、候选页和提交文本，没有差异；客户端缓冲区分配失败时提交文本留在 Context 中，之后只交付一次；打开时内存不足不泄漏。
- harness：五笔86、拼音、日语各新增学习用例（`@learning on / off`、`@forget` 指令），SDL 的 11 组 CTest 全部通过。拼音整句评测仍为 97/98。
- UEFI x64 / AArch64 构建无警告。QEMU 中 `PrimeTest.efi learn`（`tools/qemu/qemu_smoke.py --set ime.learning=true`）在两种架构上 32 项全部通过：客户端加载 PrimeDxe、两个 Context 互不影响、有 Context 时 `UnloadImage` 返回 `EFI_ACCESS_DENIED`、学习后 `user/wubi86.dict` 写入且没有残留 `.tmp`、卸载后重新加载驱动、学到的顺序从 ESP 读回。随后的 `PrimeTest.efi` 找到常驻驱动，19 项通过；Shell 中 `load PrimeDxe.efi` 报告已安装。
- QEMU x64 中先运行 Notepad（加载驱动并输入拼音），退出后再运行 Keyboard Inspector：状态栏显示 `PrimeDxe (resident)`，打开拼音用时 3 ms；`driver = off` 时为进程内引擎，用时 328 ms。

### 与 plan.md 的差异 / 实现决定

- 应用不直接持有 Engine，而是通过客户端；进程内回退也经过协议代码。因此 SDL 构建同样需要 EDK2 头文件（主机编译器按主机架构选 `X64` 或 `AArch64` 目录）。
- 新增 `platform/uefi/uefi_base.c`：时间和文件函数从平台层拆出，驱动与应用共用；新增原子替换 `prime_platform_replace_file()`（UEFI 用 SetInfo 改名，SDL 用 `SDL_RenamePath`）。`prime_host_t` 末尾增加可选的 `write_file`。
- libc 的堆按映像的数据类型分配（应用 EfiLoaderData，驱动 EfiBootServicesData）。
- 客户端加载驱动时在 LoadOptions 传 `quiet`，驱动不向 ConOut 输出，避免覆盖应用的图形画面；从 Shell 加载时打印一行信息。
- 学习只调整已有候选的顺序（形码、日语）或补充用户选过的词和词组（音码），不影响 Viterbi 的整句结果；日语按整个文节的读音记录，例如学到「きしゃ → 汽車」后，「きしゃが」作为另一个文节不受影响。
- 新增 `apps/primetest/`（PrimeTest.efi，纯文本），`qemu_smoke.py` 新增 `--run`（可重复，写入 startup.nsh）和 `--set`（修改临时 ESP 中的 prime.ini）。

### 未完成 / 已知限制

- 学习不影响整句解码；日语只在相同文节读音时生效。词频学习之外的造词（形码 encoder 规则）未实现。
- 驱动只在启动时读取 prime.ini，修改后需 `unload` 再加载。应用异常退出而没有销毁 Context 时，驱动无法卸载。
- Secure Boot 下未签名的 PrimeDxe 无法加载（客户端回退到进程内引擎），签名说明留到 M8。实机 FAT 的断电可靠性和只读介质行为尚未在硬件上验证。

## M10 第一步：Windows TSF 前端 — 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| 形态 | `platform/tsf/`：进程内 COM DLL `PrimeTsf.dll`（C++17，无异常 / RTTI / STL，静态 CRT），只导入 kernel32、user32、gdi32、advapi32、ole32、oleaut32；x64 约 300 KB（含 19 KB 图标），x86、ARM64 各一个 |
| TSF 接口 | `ITfTextInputProcessorEx`、`ITfThreadMgrEventSink`、`ITfKeyEventSink`、`ITfCompositionSink`、`ITfDisplayAttributeProvider`（三种文节状态）、`ITfInputProcessorProfileActivationSink`、`ITfCompartmentEventSink`（OPENCLOSE 同步）、`ITfThreadFocusSink`；托盘输入模式按钮（`GUID_LBI_INPUTMODE`，图标按方法的 indicator 绘制，左键开关，右键方法菜单） |
| 按键 | `platform/win32/win32_key_translate.c`（C，不含 `<windows.h>`）：VK + 扫描码 + 键盘状态 + ToUnicodeEx 文本 → `prime_key_event_t`；`[keymap.windows]`；按 Weasel 的做法在 `OnTestKeyDown` 中处理并记住结果；单击 Shift 开关（Ctrl / Alt / Win 按住时不算） |
| 组字 | edit session 每次按 Core 当前状态同步（提交文本、内嵌 preedit、显示属性、光标）；UTF-8 → UTF-16 偏移在 `platform/win32/win32_utf16.c` |
| 候选窗 | 不激活的 popup，GDI 双缓冲，按窗口 DPI 选字体；中文横排、日文竖排（`candidate_layout`）；鼠标点击选字；`GetTextExt` 失败时用系统光标位置 |
| 词典与内存 | `read_file` 用只读文件映射（`FILE_SHARE_DELETE`），`free_file` 解除映射；每进程每 profile 一个 engine；不做 CRC，结构检查保留 |
| 配置 | `prime.ini` `[windows]`：各 profile 的方法、`enabled`、`shift_toggle`、`candidate_layout`；`PRIME_TSF_LOG=<文件>` 写日志 |
| 构建与安装 | CMake 选项 `PRIME_DESKTOP` / `PRIME_WINDOWS_IME` / `PRIME_BUILD_DATA`；preset `win-x64`（含数据）、`win-x86`、`win-arm64`（只有 DLL）；`scripts/tsf.ps1 install / uninstall`（管理员） |

### 验证

- 主机单元测试新增 Windows 按键翻译（字母大小写、Ctrl / AltGr / Alt、Alt+` 的 VK_KANJI、F11 / F12 不绑定、日文键、小键盘与 Num Lock、修饰键、补充平面字符）和 UTF-16 转换，共 51421 项通过；SDL 的 11 组 CTest 全部通过。
- `win-x64`、`win-x86`、`win-arm64`、`uefi-x64`、`uefi-aa64` 构建无警告。
- 进程内冒烟测试（不注册，直接用类工厂在 TSF 线程管理器上 ActivateEx / Deactivate）：显示属性枚举 3 项，激活时打开拼音词典（19 MB 映射 + 结构检查）15 ms，最后 `DllCanUnloadNow` 为 S_OK。
- 安装后在 Notepad3（Scintilla，x64）中实测简体 profile：拼音内嵌 preedit 和下划线、候选窗位置与分页、空格 / 数字 / 鼠标选字、整句（woshizhongguoren → 我是中国人）、全角标点、Esc 取消、Enter 提交原文、单击 Shift 开关、`Ctrl+Shift+Space` 切到五笔（wqvb → 你好）、托盘显示「拼」；输入中点击文档其他位置，应用终止组字后继续输入正常。

### 与 plan.md 的差异 / 实现决定

- 不做"安装时校验"：词典在构建时由 dicttool 自检，运行时 `verify_checksum = false`。
- 每个 profile 一个 engine（各自的方法列表），engine 缓存到 DLL 卸载；IME 关闭时只把开关和 `method_next` 交给 Core。
- F11 / F12 在 Windows 上不绑定，开关为 `Zenkaku`、`Ctrl+Space`，切换方法为 `Ctrl+Shift+Space`。
- 焦点离开、切换 profile、停用时按显示内容提交；组字立即脱离，由单独的 edit session 在原文档结束。
- TSF 前端直接使用 Engine API，不经过协议客户端。

### 未完成 / 已知限制

- 只在 Notepad3 中实测了简体中文；繁体、香港、日语 profile、32 位程序、ARM64、商店应用 / 浏览器 / 控制台和 WinPE 尚未实测。
- 学习关闭（多进程用户词典待做）；没有 UILess 模式和安全桌面（`TIPCAP_SECUREMODE`）支持。
- 应用自己终止组字时，文档保留显示的 preedit（如拼音字母）。
- 托盘按钮的右键菜单以隐藏的候选窗为所有者，点击菜单外部时可能不会立即关闭。

## 键盘布局与字符补偿（plan.md §7.1）— 完成（2026-11-29）

| plan.md 条目 | 实现 |
|---|---|
| 布局表 | `include/prime_layout.h`、`core/layout.c`：`layouts/*.ini` 的 `[keys]`（HID usage → 4 个层级 / 死键 / 非字符键）和 `[compose]`；`ansi.ini` 的 `[keys]` 与 UsbKbDxe 默认 US 布局一致，并作为内置默认 |
| HII Keyboard Layout | `platform/uefi/uefi_key_translate.c` `prime_uefi_layout_from_hii()`（`EFI_KEY` → usage，主机可测）；`uefi_platform.c` 在启动时用 `GetKeyboardLayout()` 读取 |
| 字符补偿 | `prime_layout_remap()`：固件字符反查键位 → 键盘布局字符；Caps Lock、固件忽略的 AltGr、Ctrl 组合键、死键 |
| 布局 | `jis109.ini`（补 `[keys]`，UEFI 下 `ime_toggle = Zenkaku, F12`）、新增 `de.ini`、`fr.ini`、`uk.ini` |
| 配置 | `prime.ini` `[keyboard] firmware_layout = auto / us / off`；应用通过 `prime_platform_load_keyboard()` 加载 keymap 和布局 |
| 诊断 | 事件标志 `PRIME_KEYF_REMAPPED`（协议同步追加 `EFI_PRIME_KEYF_REMAPPED`）；Keyboard Inspector 显示固件布局来源和补偿前的字符；启动日志列出无法输入的字符 |

### 验证

- 主机单元测试新增 `test_layout`：语法与错误行、内置 US 与 UsbKbDxe 一致、所有随附布局在 US 固件下没有无法输入的字符、US→US 不改动任何 ASCII 字符、德语 / 法语 / 英国 / JIS 的逐键补偿、Caps Lock、AltGr、死键（组合、空格、重复、Backspace 取消、不组合时输出两个事件）、Ctrl 组合键、HII 布局解析与损坏输入。共 51640 项通过；SDL 的 11 组 CTest 全部通过。
- `uefi-x64`、`uefi-aa64` 构建无警告。
- QEMU x64（OVMF，`layout = de`）：日志显示固件布局来自 HII；在 Notepad 中按 US 键位发送按键，得到 `zy éô "öäüß @<>|€ Ö´x`，ISO 键（`less`）被 OVMF 丢弃，符合预期。
- QEMU x64（`layout = jis109`）：Shift+0、AltGr+^、AltGr+Shift+^、AltGr+/、AltGr+Shift+/、Shift+2、@、Shift+@、]、:、Shift+7 得到 `_\|\_"@`]:'`；半角/全角（`` ` ``）打开 IME，状态栏显示 `Zenkaku, F12: ON`。
- QEMU AArch64（AAVMF，`layout = de`）：固件布局同样来自 HII，得到 `zy éö@<`。
- `PrimeTest.efi learn`：32 项通过。

### 与 plan.md 的差异 / 实现决定

- 补偿放在 Core（`prime_layout_remap()` 只处理归一化后的 `prime_key_event_t`），平台层只负责读取固件布局并保存死键状态；SDL / Windows 由系统布局产生字符，不做补偿。
- 固件布局优先取 HII（OVMF / AAVMF 中即 UsbKbDxe 安装的 US 布局，与内置表一致）；若厂商 USB 栈不遵守 HII，可设 `firmware_layout = us` 或 `off`。
- 固件丢弃的键（JIS ろ / ¥、ISO 0x64）不能恢复，改为把字符补到该布局里空闲的层级，见各 `layouts/*.ini` 的注释。
- 没有 `[keys]` 段的布局文件（旧版）不做补偿。

### 未完成 / 已知限制

- 固件不置位 `EFI_SHIFT_STATE_VALID` 时无法识别 AltGr，各布局的 AltGr 层（包括上述替代字符）都不可用；JIS 的 `_` 仍可用 Shift+0 输入。
- 小键盘不参与补偿：AZERTY 上小键盘数字会变成主键区的 `&é"…`。
- 若固件布局中两个键产生同一字符（如厂商把 0x64 也映射为 `\ |`），只能按第一个键补偿。
- `layout = ansi`（默认）而固件已本地化时，字符会被补偿回 US；这种情况需设 `firmware_layout = off`。
- 韩文 한/영、한자 键同样被丢弃，尚无韩文布局文件；用 F12 开关。
- 只在 QEMU 中验证，尚未在实机和厂商固件上测试。

## M6：Markdown Renderer — 完成（2026-11-30）

| plan.md 条目 | 实现 |
|---|---|
| MD4C | `deps/md4c`（submodule，`f9e5eb2`），编译 `md4c.c` 和 md4c-html 的 `entity.c`（命名实体表），`MD4C_USE_UTF8`；UEFI 下只用 libc shim 已有的函数，未新增 shim |
| 文档树 | `widgets/markdown/prime_md.c`（不依赖 LVGL）：MD4C 回调 → 块节点树 + 带样式的文本段；实体解码、NUL → U+FFFD、软换行在两个宽字符之间去掉空格（中日文段落折行不插空格）、代码块 Tab 展开为 4 列、紧凑列表的行内文本补成段落、容器嵌套超过 16 层时并入最深一层；`prime_md_dump()` 输出文本形式供测试 |
| 原生 LVGL 渲染 | `widgets/markdown/prime_markdown.c`：段落、标题用 spangroup（每个文本段一个 span），代码块为底色框内自动换行的 label，列表 / 引用 / 提示块 / 脚注为嵌套 flex 容器，表格为 grid（列宽按内容并压缩到可用宽度，单元格内换行，同一行等高，1 px 间隙作表格线），水平线为色条 |
| 方言 | CommonMark + GitHub 扩展（表格、删除线、任务列表、宽松自动链接、`> [!NOTE]` 等提示块、脚注）；不支持 HTML（`MD_FLAG_NOHTML`，按原文显示）；图片显示为 `[替代文字]` |
| Unifont 样式变通 | 标题：H1 两倍伪粗体、H2 两倍、H3–H6 伪粗体加颜色，H1/H2 下有横线；粗体：`prime_unifont_create_ex(..., PRIME_UNIFONT_BOLD)` 在加载器中把字形与右移一个字体像素的自身叠加，宽度加 1；斜体以颜色区分；行内代码、链接（下划线）、删除线（删除线装饰）各有颜色 |
| 组件接口 | `prime_markdown_set_text()`、`append_text()`、`clear()`、`set_fonts()`、`scroll_to_source()`、`handle_key()`。每次更新整篇重新解析，但保留首尾未变化的顶层块的控件，只重建中间变化的块（流式追加时通常只重建最后一块）；含表格时宽度变化后异步重建 |
| Raw / Preview | Notepad 的 Ctrl+P 切换（F1–F5 已占用），预览只读：方向键、PageUp/Down、Space / Shift+Space、Home/End 滚动，Esc 或 Ctrl+P 回到原文；进入预览前提交组字并滚动到光标所在的块；查找、跳到行先回到原文；新建、打开、切换字体时刷新预览；标题栏和状态栏显示预览模式 |

### 验证

- 主机单元测试新增 `test_markdown`：行内样式与组合、Setext 标题、软 / 硬换行（含中日文）、实体（命名、两码点、十进制 / 十六进制、0、代理、越界、未知）、NUL、图片、HTML 原样显示、脚注编号与顺序、自动链接、代码块（语言、Tab 展开、宽字符、空块、缩进代码）、列表（嵌套层级、起始编号、松紧、任务）、引用嵌套、提示块、表格（对齐、补齐缺失单元格）、嵌套深度上限、块比较与源位置、3000 个随机输入的索引检查、dump 截断。共 54693 项通过。
- `test_notepad` 新增：Ctrl+P 进入预览、只读、滚动键、流式追加只重建一块且保留未变化控件、中间修改只重建一块、清空、F2 回到原文、组字中按 Ctrl+P 先提交、F5 换字体后重建、长单元格表格压缩到预览宽度并换行且同一行等高。SDL 的 11 组 CTest 全部通过。
- `uefi-x64`、`uefi-aa64`、`win-x64` 构建无警告；Notepad.efi（x64）约 1.5 MB。
- QEMU x64 / AArch64（`qemu_smoke.py --copy tests/markdown/sample.md --app "Notepad.efi sample.md"`）截图检查 `tests/markdown/sample.md` 的全部元素。QEMU x64 中预览 plan.md（41 KB，168 个顶层块）：建立控件约 250 ms（TCG），PageDown 和 End 滚动正常，长段落、宽表格在 1280 像素宽度内换行。

### 与 plan.md 的差异 / 实现决定

- 预览切换键为 Ctrl+P（plan.md §8.2 未指定；F1–F5 均已分配给帮助、查找、Keyboard Inspector 和字体）。
- 解析与渲染分为两层：MD4C 回调先整理成文档树（可在主机测试、可比较），再生成控件；而不是在回调中直接创建 LVGL 对象。
- 代码块自动换行而不是横向滚动：只用键盘时无法单独滚动某个代码块。
- 表格没有用 `LV_GRID_ALIGN_STRETCH`：LVGL 按子对象的内容高度计算拉伸行的高度，不含 padding；改为自行计算每行的高度。
- `tools/qemu/qemu_smoke.py` 新增 `--copy FILE`，把额外文件放进临时 ESP 的 `EFI\PRIME`。

### 未完成 / 已知限制

- P1：链接跳转、复制代码块未实现（链接只显示样式）。不支持鼠标滚轮（与编辑器相同），可用鼠标 / 触摸板拖动。
- 每次更新都完整解析；控件数随文档长度增长，超大文件未设上限。
- 斜体只用颜色表示；粗体是伪粗体，字符宽 1 像素，等宽对齐在粗体处会错开。
- 表格最多 64 列，过宽时各列至少保留 4 个字符宽，可能超出可视宽度（被裁掉）。
- 尚未在实机固件上测量建立预览的耗时。

## M9（部分）：韩文两套式输入 — 完成（2026-11-30）

| plan.md 条目 | 实现 |
|---|---|
| Composition Engine（§3.3） | `engines/hangul/hangul.c`（engine `hangul`，不需要词典）：一次组一个现代音节（U+AC00–D7A3），未成音节的字母以兼容字母（U+3131–3163）显示；状态是该音节每输入一个字母后的样子，放在 context 的 union 中（不额外分配内存） |
| 方法文件 | `methods/hangul/hangul2.ini`（`hangul2`，한국어 두벌식，indicator 가）：`[hangul]` 中 `键 = 字母`（未单列的大写字母按小写处理），`initial. / medial. / final.<字母><字母> = <结果>` 定义组合；新增键盘或组合规则只改 ini |
| 组字规则 | 元音后的辅音成为收音；收音后接元音时移到下一音节（각 + ㅏ → 가가），两键组成的双收音只移走后一半（닭 + ㅏ → 달가）；不能作收音的 ㄸ ㅃ ㅉ、不能组合的字母开始新音节；两个辅音组成单独的双收音（ㄱ + ㅅ → ㄳ，再接元音 → ㄱ사）；Backspace 每次删一个字母 |
| 其他按键 | 组字中输入不属于键盘的字符：先提交音节再输出该字符；Esc 提交；Enter、方向键、Tab、Ctrl 组合键等先提交，按键再交给应用；Caps Lock 不影响字母（只看 Shift） |
| 按键 | 默认 keymap 的 `ime_toggle` 加上 `Hangul`（SDL 的 LANG1；`ansi`、`de`、`fr`、`uk` 布局同步） |
| 配置 | `prime.ini` `[ime] methods` 末尾加入 `hangul2` |

### 验证

- 主机单元测试新增 `test_hangul`：11172 个现代音节逐个按键输入、逐字母 Backspace 回到空、提交动作；Caps Lock 与 Shift；Enter 提交并交给应用；关闭 IME 时提交；无候选、重置；union 中残留其他引擎的状态；方法文件中自定义的组合（libhangul 默认表的 ㄱㄱ = ㄲ）；9 种无效选项被忽略并记录；每一键在每次内存分配失败时的原子性（plan.md §6）。共 137886 项通过。
- 新增 `tests/harness/hangul2.txt`（69 例：안녕하세요、收音移动与双收音拆分、复合元音、单独字母、Backspace、标点 / Esc / 方向键 / F12 / Ctrl 组合键）；SDL 的 12 组 CTest 全部通过。
- `uefi-x64`、`uefi-aa64`、`win-x64`、`win-x86` 构建无警告。
- QEMU x64（`--set ime.methods=hangul2`）：Keyboard Inspector 中输入 `dkssudgktpdy gksrmf` + Shift+R `kcl`，得到「안녕하세요 한글까」，preedit 为 [치]，Unifont 正常显示谚文音节和兼容字母；OVMF 不报告 Shift 状态时，大写字符本身足以区分 ㄲ。

### 与 plan.md 的差异 / 实现决定

- 引擎目录为 `engines/hangul/`，而不是 plan.md 目录树中的 `engines/composition/`：日文罗马字已在 `engines/japanese/romaji.c`，两者的状态机没有可以共用的部分。
- 没有移植 libhangul（LGPL-2.1，不能静态链接进 MPL 的 EFI 二进制）：按 Unicode 的音节公式和两套式的规则重写，只把 libhangul 的行为作参考。默认组合表采用 Windows 韩文 IME 的习惯（双辅音用 Shift，ㄱㄱ 不组合）；libhangul 的默认表另外组合 ㄱㄱ、ㄷㄷ、ㅂㅂ、ㅅㅅ、ㅈㅈ，可在 ini 中加上。
- 只支持现代字母：Unifont 和 LVGL 不能对古谚文的组合字母序列做字形组合；三套式、罗马字键盘未做。

### 未完成 / 已知限制

- 汉字转换（한자 键、hanja 词典）未做。
- 固件丢弃 한/영 键，UEFI 下仍用 F12 开关、F11 切换方法。
- 两套式按 US 键位定义；在非 QWERTY 布局（`de`、`fr`）上按的是该布局的字符，不是 US 键位。

## M10：Windows TSF 韩语 profile — 完成（2026-11-30）

| 条目 | 实现 |
|---|---|
| Profile | `platform/tsf/dll.cpp` 新增 `ko_KR`（LANG_KOREAN，「PRIME 한국어 입력기」，默认方法 `hangul2`）；`prime.ini` `[windows] ko_KR = hangul2` |
| 按键 | `prime_win32_key_t.korean`：韩语 profile 下 VK 0x15 / 0x19 译为 `PRIME_KEY_HANGUL` / `PRIME_KEY_HANJA`（与 `VK_KANA` / `VK_KANJI` 同值，其他 profile 不变），忽略修饰键（韩文布局的右 Alt 也产生 0x15）；`[keymap.windows]` 的 `ime_toggle` 加上 `Hangul`（`ansi`、`de`、`fr`、`uk`、`jis109` 同步）。한자 键暂无动作：组字中按下时提交音节 |
| 组字 | 韩语 profile 下把整个组字音节设为 interim character 选区（`fInterimChar`，块状光标）；否则 IMM 程序（经 CUAS，如 Notepad3）会在每次更新后立即结束组字，每个字母单独上屏 |
| 指示 | `Profile` 增加开 / 关时的指示文字和菜单中「关闭」项的名称（取代按日语特判）：韩语为 가 / A / 영문；`hangul2.ini` 的 indicator 改为 가（Windows 韩文 IME 的习惯） |

### 验证

- 主机单元测试：韩语 profile 下 0x15（带右 Alt）→ Hangul → `ime_toggle`、0x19 → Hanja（无动作）、字母不受影响；非韩语 profile 下 0x15 仍是假名键。SDL 的 12 组 CTest 全部通过。
- `win-x64`、`win-x86`、`win-arm64`、`uefi-x64` 构建无警告。
- 安装后（用户语言列表加入 ko-KR，只含 PRIME 的韩语 TIP）：
  - Notepad3（Scintilla，经 CUAS）：`dkssudgktpdy` + 空格 + `ekfrk` 得到「안녕하세요 달가」，Shift+R、Backspace 逐字母删除、`.` 先提交再输出、Enter 提交并换行；`SendInput` 发送 VK 0x15 开关 IME（关闭时输出 `rk`，再按打开后得到 가）。修正 interim character 之前，日志显示每次 edit session 中组字都被应用结束。
  - Word：同样输入正常，组字为块状光标，没有被应用结束的组字。

### 未完成 / 已知限制

- 汉字转换（한자 键）未做。
- 没有写 `GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION`（韩文 / 英文模式只通过 OPENCLOSE 表示）；依赖转换模式的程序可能显示不一致。
- Word 打开文档时把 OPENCLOSE 设为关闭，且会按文档语言自动切换键盘（中文文档切到微软拼音）：需按 Shift / 한/영 打开，或关闭 Word 的「自动切换键盘以匹配周围文字的语言」。
- 只实测了 Notepad3 和 Word（x64）；32 位程序、浏览器、UWP 应用未测。实体 한/영 键（扫描码 0xF2）和右 Alt 是否产生 VK 0x15 取决于键盘驱动的类型设置，未在韩文键盘上测试。

## M5 及后续审查修复（2026-11-30）

- 注音在组字时识别标准大千键盘的 Shift+数字。harness 使用与平台相同的键值。音码候选和预编辑扩容失败时回滚本次按键。
- EFI Context 销毁后，其句柄持续失效。编辑器取回提交文字失败时保留当前输入目标。SDL 将文件读取错误与文件不存在分开处理。用户词典从 `.tmp` 恢复后，先把恢复副本提升为主文件，再写下一次保存内容。
- TSF 编辑会话绑定原文档。宿主确认写入后才消费提交文字。卸载按安装清单移除文件并清理空目录。没有清单的旧安装根据 COM 注册路径和构建产物的哈希识别文件。
- Markdown 按文档树遍历增量更新，保留未变化的首尾控件，省去顶层块索引数组。

SDL 的 12 组 CTest 通过，拼音整句为 97/98。UEFI 和 Windows 的五个 Release preset 构建无警告。QEMU x64 验证注音 Shift+2、Markdown 示例预览和从 `.tmp` 恢复学习词典，`PrimeTest.efi learn` 通过 32 项。Windows TSF 在系统线程管理器中完成 DLL 激活和停用，COM 测试桩覆盖延迟焦点切换、会话取消和写入失败重试。安装和卸载的文件操作在隔离目录验证，Windows 记事本输入尚未实测。

## M7：地区字形（FreeType + Noto Sans CJK）— 完成（2026-11-30）

| plan.md 条目 | 实现 |
|---|---|
| 引入 FreeType | `deps/freetype` submodule（上游 master，固定 commit），`cmake/freetype.cmake` 只编译 base、sfnt、cff、psaux、pshinter、psnames、truetype、smooth；`widgets/font/freetype/`：`prime_ftoption.h`（在上游默认值上去掉 zlib / LZW、Mac 资源分支、环境变量、SVG、AGL）、`prime_ftmodule.h`、`prime_ftsystem.c`（不用 stdio，只支持流）。freestanding 编译无需新增 libc 函数 |
| 按需读取 | 平台层新增 `prime_platform_file_open / read / close`（UEFI：SetPosition + Read；SDL：SDL_IOStream）；`widgets/font/prime_fontfile.c`：4 KiB 块缓存（1 MiB，4 路组相联，≥ 16 KiB 的读取直接读源），FreeType 经 `FT_OPEN_STREAM` 回调读取，每个 face 一个 `FT_StreamRec` |
| Super OTC 与地区 | `prime_fontfile_faces()` 读出 TTC 每个 face 的 `name` 表（ID 16/17 优先，Windows 英文记录优先，UTF-16 代理对转 UTF-8）；`prime_font_select_face()` 按地区代码、Mono、字重打分，不依赖 face 序号 |
| LVGL 字体 | `widgets/font/prime_ftfont.c`：库对象持有文件和 `FT_Library`（内存走 LVGL 堆），同一 face 由多个字号共享，每个字体一个 `FT_Size` 和 LRU 字形缓存（A8 位图 + 度量，按字节限额淘汰，缺字也缓存）；`get_glyph_bitmap` 复制到 LVGL 提供的 draw buffer，取 bitmap 前被淘汰的字形会重新渲染；无粗体 face 时用 `FT_GlyphSlot_Embolden` |
| 字体组装 | `widgets/font/prime_fontset.c`：`[font] file / outline / region / size / cache`；角色 UI（Mono Regular）、TEXT（Sans Regular）、BOLD、H1（Bold 2x）、H2（Bold 1.5x）、LARGE（Mono 2x）；每个 FreeType 字体以同尺寸的 Unifont 为 fallback，再到 Montserrat；字体文件缺失或无法解析时整组回退到 Unifont（JP 地区用 unifont_jp.bin） |
| 地区字形选择 | `region = auto` 时取当前输入法的 `language`（zh_CN→SC，zh_TW→TC，zh_HK / yue_HK→HK，ja→JP，ko→KR，其他语言保持当前地区）；Notepad 在 IME 状态回调中、Keyboard Inspector 在按键处理后检测方法切换，用 `lv_async_call` / 直接重建字体。F5（Notepad）/ F2（Keyboard Inspector）在 自动 → SC → TC → HK → JP → KR → Unifont 间循环 |
| Markdown | `prime_markdown_fonts_t` 末尾加 `code`：代码块和行内代码用等宽字体；正文用比例字体，粗体为真正的 Bold 字重 |
| 部署 | `scripts/fetch-deps.ps1 -NotoCJK` 下载 2.004 Super OTC（校验 SHA-256），许可证文件总是下载；`ref/NotoSansCJK.ttc` 存在时部署为 `fonts/NotoSansCJK.ttc`（`PRIME_NOTO_CJK_FONT` 可改），连同 `licenses/NotoSansCJK-OFL-1.1.txt` 和 `licenses/FreeType-FTL.txt`；`prime.ini` 默认 `outline = fonts/NotoSansCJK.ttc` |

### 验证

- 新增 `test_font`（SDL dummy，`--data stage`），4079 项：块缓存与直接读取逐字节一致（3000 次随机读取、末尾不完整块、越界、读源失败不缓存）；合成 TTC 的名字解析（记录优先级、Mac Roman、代理对、单字体文件、非字体）；逐字节截断和 3000 次随机损坏不越界、名字始终是合法 UTF-8；地区解析与语言映射；45 个 face 的选择；Liberation Sans（TrueType）的度量、位图、粗体、缺字回退、控制字符、1 字节缓存的淘汰与重新渲染；300 次截断 / 损坏的 TTF 交给 FreeType 不崩溃；Noto 存在时核对 45 个 face 的名字、Mono 的半角 / 全角宽度（8 / 16 px）、行高 20 / 基线 4、SC 与 JP 的「直」位图不同、64 个汉字只读源不到 200 次；字体组合的配置解析、选择循环、各种回退。
- SDL 的 13 组 CTest 全部通过；`uefi-x64`、`uefi-aa64`、`win-x64`、`win-x86` 构建无警告。
- QEMU x64：Keyboard Inspector 状态栏显示 `Noto Sans Mono CJK SC 16px`。Notepad 打开 `tests/markdown/regions.md`，F5 依次切换五个地区和 Unifont，第 5 行 20 个地区差异字的截图两两逐像素比较，六种结果互不相同（TC 与 HK 最接近，JP 与 KR 次之）；每组字体加载 127–129 ms，Unifont 15 ms。F12 打开 IME 后 F11 切到日语，字体自动变为 JP（与手动 JP 截图逐像素一致），日语候选窗正常；再切到倉頡，变为 HK。Ctrl+P 预览中标题和粗体为 Noto Sans CJK Bold，代码块为等宽字体。
- QEMU AArch64：同一文件切换到 HK，每组 78 ms，显示正常。

### 与 plan.md 的差异 / 实现决定

- 字体文件名沿用上游 `NotoSansCJK.ttc`（plan.md 原写 `cjk.ttc`），便于对应许可证；字体可选，CI 不下载（`test_font` 跳过 Noto 部分）。
- 不用 LVGL 自带的 `lv_freetype`：它按路径打开（需要 lv_fs 驱动），不支持自定义流和按名字选 face，也不能共享我们的块缓存。
- 编辑器和界面用 Noto Sans Mono CJK 而非比例字体：保持列对齐，与 Unifont 的宽度规则一致。
- 一个 CJK face 打开后约占 2.1 MiB LVGL 堆（CFF 的 charset / FDSelect 等），Notepad 的一组字体用 3 个 face，加上字形缓存（每个字体最多 1 MiB）不超过约 12 MiB；切换地区时新旧两组短暂并存。

### 未完成 / 已知限制

- 没有字距调整和 OpenType 特性（GSUB 的 `locl` 等）：地区差异完全靠选择 face；竖排、比例假名、合字都没有。
- 只在 QEMU 上测过：实机 FAT 驱动上 117 MB 文件的随机读取性能、首屏渲染耗时未测。界面缩放为 2 时字号为 32 px，未单独检查。
- 切换地区会重新打开 face 并清空字形缓存，没有保留最近用过的 face。
- 字形缓存按字体计算，字体多时总量可能超过预期；`cache` 只控制单个字体。

## M10：Windows TSF 支持 Windows 7（YY-Thunks）— 完成（2026-11-30）

此前 x86 / x64 的 `PrimeTsf.dll` 静态导入 `GetDpiForWindow` 和 `SystemParametersInfoForDpi`（Windows 10 1607 起才有），在 Windows 7 到 Windows 10 1511 上无法加载；MSVC 14.50 起官方也不再支持以 Windows 7/8/8.1 为目标。

| 项目 | 内容 |
|---|---|
| 依赖 | YY-Thunks 1.2.3 的 Lib 包（MIT，供 lld-link 使用）。`scripts/fetch-deps.ps1` 下载后按 GitHub 给出的 SHA-256 校验，只解出 x86 / x64 的 Windows 7 导入库（不含 OneCore、mincore 等每个架构约 90 MB 的总库）、Windows 7 导出表、LICENSE 和 ThunksList.md，共约 24 MB；`-WindowsOnly` 只取 YY-Thunks |
| 链接 | `platform/tsf/CMakeLists.txt` 把目录下的全部 `.lib`（除 vertdll.lib：它导出 memcpy 等 CRT 函数）按完整路径放在其他库之前。不用 `-L`：clang 把 SDK 目录排在 `-L` 前面；而按文件名，lld-link 不再搜索同名库，`-lkernel32` 和 thunk 用 `/DEFAULTLIB` 引入的 runtimeobject.lib 等都取 YY-Thunks 的版本（只给 kernel32 / user32 时，SDK 的 runtimeobject.lib 会带进 Windows 8 才有的 `api-ms-win-core-winrt-string-l1-1-0.dll`）。`/SUBSYSTEM:WINDOWS,6.01`。ARM64 不变 |
| 检查 | `tools/check_win7_imports.py` 解析 PE 导入表（PE32 / PE32+，按名字和序号），与 YY-Thunks 的 `Config/<arch>/6.1.7600.txt` 比对，在静态 CRT 构建（win-x64、win-x86）链接后运行，不通过则构建失败 |
| 部署 | win-x64 的 stage 增加 `licenses/YY-Thunks-MIT.txt` |
| CI | win-x86 也缓存并获取 `ref/`（`-WindowsOnly`，缓存键与完整的 `ref/` 分开） |

### 验证

- `win-x64`、`win-x86`、`win-arm64` 构建无警告；`sdl` 的 13 组 CTest 通过。
- x64 / x86 DLL 的导入表只有 kernel32、user32、gdi32、advapi32、ole32、oleaut32、ntdll，全部函数在 Windows 7 导出表中；`GetDpiForWindow`、`SystemParametersInfoForDpi` 不再出现在导入表中，SRW 锁照常直接导入（Vista 起就有）。头部的 OS / 子系统版本为 6.01。
- 检查脚本对本机 Windows 11 的 `System32\cmd.exe`、`SysWOW64\cmd.exe` 报出 `api-ms-win-crt-*` 等缺失项。
- 本机（Windows 11）以 64 位和 32 位进程 `LoadLibrary` 两个 DLL 成功。

### 未完成 / 已知限制

- 没有在 Windows 7 / 8.1 / Windows 10 1511 上实测加载和输入；Windows 11 的记事本中输入和候选窗（DPI 改由 thunk 查找）正常。
- Windows 7 上 `GetDpiForWindow` 退回系统 DPI；Windows 8.1 上 thunk 用 `GetDpiForMonitor` 取得显示器 DPI，而 `SystemParametersInfoForDpi` 退回系统 DPI 的度量，多显示器、不同缩放时候选窗字号可能不一致。
- `ToUnicodeEx` 的 flag 4 在 Windows 10 1607 之前被忽略，死键布局下会消耗死键状态（plan.md §7.4）。

## M10：Windows 安装程序 PrimeSetup.exe — 完成（2026-11-30）

`scripts/tsf.ps1` 在 Windows 7 自带的 PowerShell 2.0 上无法运行（`Get-FileHash` 要 4.0，脚本中的 `$PSScriptRoot` 要 3.0），WinPE 默认没有 PowerShell，而且脚本直接读取仓库的 `build/`，不能分发。安装与卸载改由 C 程序完成。

| 项目 | 内容 |
|---|---|
| 程序 | `platform/tsf/setup.c`：C + Win32（kernel32、advapi32），静态 CRT，控制台程序；x86 / x64 链接 YY-Thunks 并检查 Windows 7 导入表，ARM64 也构建。清单要求管理员权限（`requireAdministrator`，supportedOS 7–11），图标同 DLL。由 UAC 或双击打开的控制台窗口在结束时等待按键 |
| 用法 | `PrimeSetup [install] [目录]`、`PrimeSetup uninstall [目录]`，默认 `%ProgramW6432%`（没有时 `%ProgramFiles%`）`\PRIME`；拒绝驱动器根目录、junction / 符号链接 |
| 安装包 | 程序所在目录（或其上级，供 `x86\`、`arm64\` 中的副本使用）中有 `prime.ini` 即为安装包；布局与安装目录相同：x64 的 DLL 和 PrimeSetup.exe 在顶层，x86、ARM64 的在 `x86\`、`arm64\`。`scripts/tsf.ps1 package` 从三个 preset 的 stage 组装 `build/package/PRIME` |
| 架构 | `IsWow64Process2`（动态查找）判断本机架构，没有时用 `IsWow64Process`。x64：注册顶层 DLL 和 `x86\` DLL；x86：注册 `x86\` DLL；ARM64：注册 `arm64\` DLL 和 `x86\` DLL。32 位进程经 `Sysnative` 调用本机 regsvr32；没有 `SysWOW64\regsvr32.exe`（64 位 WinPE）时不装 x86 DLL。只复制本机架构的 PrimeSetup.exe |
| 行为 | 与原脚本相同：`.prime-tsf-files` 清单（格式不变，复制前先记录）、无清单的旧安装按注册路径和内容一致认领、相同文件跳过（逐字节比较，不用哈希）、复制失败可重来。占用中的文件先改名为 `*.old` 再删除，删不掉时 `MOVEFILE_DELAY_UNTIL_REBOOT`。新增：清单中本次不再安装的文件（如旧 ARM64 安装顶层的 DLL）会被删除，仍是注册路径的 DLL 先注销；目标目录的上级不存在时逐级创建 |
| 可测部分 | `platform/win32/win32_setup.c`：包内路径分类（取代原脚本的正则）、清单逐行读取（BOM、CRLF、空行）、各架构的安装计划、x86 DLL 用哪个 regsvr32；`tests/test_core.c` 的 `test_setup` |
| 脚本 | `scripts/tsf.ps1 package|install|uninstall [-Target] [-Out]`：组装安装包，install / uninstall 运行本机架构的 PrimeSetup.exe（未提升时 `Start-Process -Verb RunAs`） |

### 验证

- `win-x64`、`win-x86`、`win-arm64` 构建无警告，x64 / x86 的 PrimeSetup.exe 通过 Windows 7 导入表检查；`sdl` 的 13 组 CTest 通过。
- 嵌入的清单只有一个 `requestedExecutionLevel`（requireAdministrator，`/MANIFESTUAC:NO` 去掉 lld-link 默认的 asInvoker）。
- 在临时目录中以 `PRIME_SETUP_TEST=1`、`__COMPAT_LAYER=RunAsInvoker` 运行 10 组场景，全部通过：全新安装（44 个文件，与 x64 应用的安装包一致，regsvr32 分别为 System32 和 SysWOW64）；重装时 DLL 不重新复制；被映射的词典和被本进程加载的 DLL 在重装时替换（Windows 11 上映射的词典直接删除、旧映射仍可读；加载的 DLL 改名为 `*.old`，非管理员时提示无法安排重启删除）；清单中多出的 `arm64\PrimeTsf.dll` 被删除并移出清单；删除清单后重装认领全部 44 个文件；清单中有 `..\evil.txt` 时拒绝且不删除任何文件；卸载后只剩用户自己的文件；junction 目标被拒绝；x86 PrimeSetup 在 64 位 Windows 上识别为 x64，经 `Sysnative` 注册顶层 DLL；参数错误、驱动器根目录、无管理员权限的提示。

### 未完成 / 已知限制

- 只在本机（Windows 11 x64）以管理员身份实际安装过：x64 / x86 DLL 分别注册到 64 / 32 位视图，5 个语言 profile 齐全，记事本中输入正常。没有在 Windows 7、32 位 Windows、ARM64、WinPE 上运行过。
- CI 仍按 preset 分别上传 stage，没有组装好的安装包 artifact。
- 不写「程序和功能」中的卸载项，也不做离线 WinPE 注册表 hive 的写入。
